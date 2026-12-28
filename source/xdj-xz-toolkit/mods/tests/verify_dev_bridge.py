#!/usr/bin/env python3
"""The developer bridge (dev_bridge.h) end to end on a Linux host: the real bridge code in a stand-in player
(test_dev_bridge_player.c), driven by the real client, tools/xz_hw_test.py.

  off        no token, or a bad one: the process makes no socket and no thread, ever
  auth       a wrong token gets nothing, on any command; other interfaces and subnets are not served
  commands   screen, keys, jog, touch, logs, recordings, status
  reload     library and image: upload, restart, and the way back from every kind of bad build; the stand-in's
             posix_spawn behaves as the unit's glibc 2.13 (test_dev_bridge_player.c)
  mutants    each guard and feature is broken in a copy of the sources, and the test named for it must fail

Usage: python verify_dev_bridge.py [--skip-mutants] [--library libxz-mods-development.so] [TEST ...]
"""
import argparse
import concurrent.futures
import contextlib
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest
import wave

TESTS = Path(__file__).resolve().parent
MODS = TESTS.parent
CLIENT = MODS.parents[2] / 'tools' / 'xz_hw_test.py'
sys.path.insert(0, str(CLIENT.parent))
sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('xz_hw_test', CLIENT)
hw = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hw)

TOKEN = 'correct-horse-battery-staple'
FLAGS = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-DXZ_DEV_BRIDGE_TEST', '-DXZ_BENCH_KEYS_NO_RUNTIME',
         '-DXZ_BENCH_SOCKET_PATH="/tmp/xzdev-no.sock"']
SANITIZERS = {'plain': [], 'asan': ['-fsanitize=address,undefined', '-fno-sanitize-recover=all'], 'tsan': ['-fsanitize=thread']}
SOURCES = ['dev_bridge.c', 'dev_bridge_runtime.c', 'xz_bench_control.c', 'bench_keys.c', 'xz_thread.c', 'sdk/xz_sdk_sha256.c']
STICK = 'media/usb1/sda1'
mods = MODS            # the tree under test: a mutant's copy while one runs
folder = None


def gcc(*arguments):
    done = subprocess.run(['gcc', *map(str, arguments)], capture_output=True, text=True)
    if done.returncode:
        raise RuntimeError(done.stderr[-3000:])


def build(name, *arguments):
    """One compile per name and tree; the parallel runs share the folder."""
    target = Path(folder) / f'{mods.parent.name}-{name}'
    if not target.exists():
        part = target.with_name(f'{target.name}.{os.getpid()}')
        gcc(*FLAGS, *arguments, '-pthread', '-o', part)
        part.replace(target)
    return target


def library(name='base', fault=0):
    return build(f'{name}-{fault}.so', f'-DBUILD="{name}"', f'-DFAULT={fault}', '-fPIC', '-shared', '-fvisibility=hidden',
                 mods / 'tests/test_dev_bridge_player.c', *(mods / s for s in SOURCES))


def program(kind='shell'):
    """rbp: 'shell' takes the bridge through LD_PRELOAD as on the unit; the sanitizer builds have it linked in."""
    linked = [] if kind == 'shell' else [*SANITIZERS[kind], mods / 'tests/test_dev_bridge_player.c', *(mods / s for s in SOURCES)]
    return build(f'rbp-{kind}', *linked, mods / 'tests/test_dev_bridge_rbp.c')


TOOLS = {
    'pidof': '''for p in /proc/[0-9]*; do case "$(readlink $p/exe 2>/dev/null)" in ROOT/root/pdj/rbp*) printf '%s ' "${p#/proc/}";; esac; done; echo''',
    'edb_streamd': 'echo start >> ROOT/edb.log',
    'losetup': '''case "$1" in "") echo "usage: losetup [-N]" >&2;; -d) rm -f ROOT/loop;; -e) for a; do image=$a; done
[ "$(cat)" = image-key ] || exit 1; printf %s "$image" > ROOT/loop;; *) exit 1;; esac''',
    'mount': 'for a; do to=$a; done; tar -xf "$(cat ROOT/loop)" -C "$to" 2>/dev/null',
    'umount': 'rm -rf "$1"/*',
}
# What the image's loader leaves behind on a cold start: its library in RAM and a wrapper in place of rbp that puts
# rbp back and starts it with the library (orchestrator.sh, install_rbp_coldboot_wrapper).
LOADER = '''#!/bin/sh
[ -f "$1/autoexec.bin" ] || exit 1
[ ! -f ROOT/tmp/xz_mod_applied ] || exit 0
[ ! -f ./broken ] || exit 1
cp ./libxz-mods.so ROOT/dev/shm/libxz-mods.so.next && mv -f ROOT/dev/shm/libxz-mods.so.next ROOT/dev/shm/libxz-mods.so || exit 1
[ -f ROOT/root/pdj/rbp.elf ] || mv ROOT/root/pdj/rbp ROOT/root/pdj/rbp.elf
printf '%s\\n' '#!/bin/sh' 'mv -f ROOT/root/pdj/rbp.elf ROOT/root/pdj/rbp' 'export LD_PRELOAD=ROOT/dev/shm/libxz-mods.so XZ_MODS_USB=/STICK' 'exec ./rbp "$@"' > ROOT/root/pdj/rbp.new
chmod 755 ROOT/root/pdj/rbp.new && mv -f ROOT/root/pdj/rbp.new ROOT/root/pdj/rbp
echo image > ROOT/tmp/xz_mod_applied
'''.replace('STICK', STICK)


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def ignores():
    """A player that ignores signals its successor must not. Without SIGCHLD nobody can wait for a child's status."""
    for number in (signal.SIGHUP, signal.SIGUSR1, signal.SIGCHLD):
        signal.signal(number, signal.SIG_IGN)


class Unit:
    """A unit's file system in a folder, and the player running in it."""

    def __init__(self, token=TOKEN, kind='shell', build='base', interface='lo', health=6, usb='/' + STICK, deaf=False):
        self.root = Path(tempfile.mkdtemp(prefix='unit-', dir=folder))
        self.port, self.kind, self.process, self.deaf = free_port(), kind, None, deaf
        for name in ('dev/shm', 'root/pdj', 'tmp', 'usr/bin', 'usr/local/pdj', f'{STICK}/VJTOOLS', f'{STICK}/XZ_RUNTIME', f'{STICK}/PIONEER REC'):
            (self.root / name).mkdir(parents=True)
        for name, text in TOOLS.items():
            tool = self.root / 'usr/bin' / name
            tool.write_text('#!/bin/sh\n' + text.replace('ROOT', str(self.root)) + '\n')
            tool.chmod(0o755)
        (self.root / 'usr/local/pdj/aes256.key').write_text('image-key')
        shutil.copy2(program(kind), self.root / 'root/pdj/rbp')
        if kind == 'shell':
            shutil.copyfile(library(build), self.ram)
        self.frame = bytes((i * 7 + i // 1664) & 255 for i in range(1664 * 960))
        (self.root / 'dev/fb0').write_bytes(self.frame)
        (self.stick / 'XZ_RUNTIME/session.txt').write_text('session line\n' * 9000)
        if token is not None:
            (self.stick / 'VJTOOLS/dev-bridge.token').write_text(token)
        self.env = {**os.environ, 'XZDEV_TEST_ROOT': str(self.root), 'XZDEV_TEST_PORT': str(self.port), 'XZDEV_TEST_INTERFACE': interface,
                    'XZDEV_TEST_HEALTH': str(health), 'XZ_MODS_ENABLE': '1', 'XZ_MODS_USB': usb}

    stick = property(lambda self: self.root / STICK)
    ram = property(lambda self: self.root / 'dev/shm/libxz-mods.so')
    own = property(lambda self: self.root / 'dev/shm/xz-dev-bridge')

    def start(self):
        env = dict(self.env)
        if self.kind == 'shell':
            env['LD_PRELOAD'] = str(self.ram)
        # An open file the player's stock code would leave inheritable.
        device = os.open(self.root / 'stock-device', os.O_CREAT | os.O_RDWR)
        os.set_inheritable(device, True)
        fixed = ['setarch', '-R'] if self.kind == 'tsan' else []
        self.process = subprocess.Popen([*fixed, './rbp', '-r', '-h two words'], cwd=self.root / 'root/pdj', env=env, pass_fds=[device], preexec_fn=ignores if self.deaf else None,
                                        stdout=subprocess.DEVNULL, stderr=open(self.root / 'stderr', 'wb'))
        os.close(device)
        self.wait(lambda: 'start ' in self.text('calls.log') or self.process.poll() is not None, 'the player to start')
        return self

    def wait(self, true, what, seconds=30):
        end = time.monotonic() + seconds
        while not true():
            if time.monotonic() > end:
                raise AssertionError(f'waited {seconds} s for {what}\n' + self.text('stderr')[-3000:] + self.text('dev/shm/xz-dev-bridge/reload.log')[-3000:])
            time.sleep(0.02)

    def listening(self):
        self.wait(lambda: 'DEV_BRIDGE_LISTENING' in self.text('dev/shm/xz-mods.log'), 'the port')
        return self

    def text(self, name):
        try:
            return (self.root / name).read_text(errors='replace')
        except OSError:
            return ''

    def bridge(self, token=TOKEN):
        return hw.Bridge('127.0.0.1', token, self.port, 10)

    def client(self, *arguments, token=TOKEN):
        return subprocess.run([sys.executable, str(CLIENT), '--host', '127.0.0.1', '--port', str(self.port), *map(str, arguments)],
                              capture_output=True, env={**os.environ, 'XZ_DEV_TOKEN': token}, cwd=self.root, timeout=120)

    def pids(self):
        return [int(p) for p in subprocess.run([str(self.root / 'usr/bin/pidof')], capture_output=True, text=True).stdout.split()]

    def end(self):
        """An orderly end, through xz_dev_bridge_stop. Its exit code, with a sanitizer's verdict in it."""
        code = None
        if self.process:
            if self.process.poll() is None:
                self.process.terminate()
                try:
                    self.process.wait(20)
                except subprocess.TimeoutExpired:
                    self.process.kill()
                    self.process.wait()
                    code = 'did not stop'
            code = code or self.process.returncode
        for _ in range(3):
            for pid in self.pids():
                try:
                    os.kill(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
        self.process = None
        return code


class Case(unittest.TestCase):
    def unit(self, **options):
        u = Unit(**options)
        self.addCleanup(u.end)
        return u.start()

    def on(self, **options):
        return self.unit(**options).listening()

    def refused(self, status, call, *arguments, **options):
        with self.assertRaises(hw.Refused) as caught:
            call(*arguments, **options)
        self.assertEqual(caught.exception.status, status, caught.exception)
        return caught.exception


class Off(Case):
    """The security invariant: without a valid token on the stick there is no bridge."""

    def assert_off(self, u):
        time.sleep(1.2)
        self.assertIsNone(u.process.poll(), u.text('stderr'))
        calls = u.text('calls.log')
        self.assertIn('start 0\n', calls)
        self.assertNotIn('socket', calls)            # not one socket() call since the process began
        self.assertNotIn('gate', calls)              # the interface thread's tick stays off
        tasks = os.listdir(f'/proc/{u.process.pid}/task')
        self.assertEqual(len(tasks), 2, 'main and the stand-in\'s interface thread only')
        links = [os.readlink(f'/proc/{u.process.pid}/fd/{n}') for n in os.listdir(f'/proc/{u.process.pid}/fd')]
        self.assertFalse([x for x in links if x.startswith('socket:')])
        self.assertFalse(u.own.exists())
        with socket.socket() as s:
            self.assertNotEqual(s.connect_ex(('127.0.0.1', u.port)), 0)
        self.assertEqual(u.end(), 0)

    def test_no_token(self):
        self.assert_off(self.unit(token=None))

    def test_bad_tokens(self):
        for token in ('', 'fifteen-chars-x', 'x' * 129, 'sixteen chars and spaces', '\n' * 40):
            with self.subTest(token=token):
                self.assert_off(self.unit(token=token))

    def test_not_a_stick(self):
        for usb in ('/tmp', '/media/usb3/sda1', '/media/usb1/sda1/..', ''):
            with self.subTest(usb=usb):
                self.assert_off(self.unit(usb=usb))

    def test_token_added_later(self):
        u = self.unit(token=None)
        (u.stick / 'VJTOOLS/dev-bridge.token').write_text(TOKEN)
        self.assert_off(u)

    def test_token_removed(self):
        u = self.on()
        with u.bridge() as b:
            b.status()
        (u.stick / 'VJTOOLS/dev-bridge.token').unlink()
        u.wait(lambda: 'port closed' in u.text('dev/shm/xz-mods.log') and len(os.listdir(f'/proc/{u.process.pid}/task')) == 2, 'the bridge to end', 5)
        with socket.socket() as s:
            self.assertNotEqual(s.connect_ex(('127.0.0.1', u.port)), 0)
        self.assertTrue(u.text('calls.log').endswith('gate 0\n'))

    def test_token_changed(self):
        u = self.on()
        with u.bridge() as b:
            b.status()
            (u.stick / 'VJTOOLS/dev-bridge.token').write_text(TOKEN + '-new')
            with self.assertRaises(OSError):
                b.status()                            # an open connection does not outlive its token either
        u.wait(lambda: 'port closed' in u.text('dev/shm/xz-mods.log'), 'the bridge to end', 5)


class Auth(Case):
    def raw(self, u, data, half_close=True):
        with socket.create_connection(('127.0.0.1', u.port), 10) as s:
            s.sendall(data)
            if half_close:
                s.shutdown(socket.SHUT_WR)
            answer = b''
            while part := s.recv(65536):
                answer += part
            return answer

    @staticmethod
    def request(command, token, payload=b'', magic=b'XZDV', version=1, flags=0, length=None):
        return struct.pack('<4sHHIIQ', magic, version, command, 77, flags, len(payload) if length is None else length) + token.ljust(128, b'\0') + payload

    def test_every_command(self):
        u = self.on()
        payloads = {hw.OP: struct.pack('<II4i', 27, 4, 0x4101, 0x10, 1, 0), hw.TAP: struct.pack('<HHI', 1, 1, 10), hw.GET: b'session',
                    hw.OTA_PUT: struct.pack('<II', 1, 0) + bytes(32 + 5000), hw.OTA_APPLY: struct.pack('<II', 1, 1) + bytes(32)}
        good = TOKEN.encode()
        for command in range(1, 10):
            token = [b'', b'wrong-token-wrong-token', good[:-1], good + b'x', good.upper(), b'X' + good[1:], b'\xff' * 128][command % 7]
            with self.subTest(command=command, token=token):
                answer = self.raw(u, self.request(command, token, payloads.get(command, b'')))
                self.assertEqual(answer, struct.pack('<4sHHIiQ', b'XZDR', 1, command, 77, -13, 0))
                with u.bridge() as b:                # the right one works, and clears the growing delay
                    b.status()
        self.assertEqual(u.text('input.log'), '')
        self.assertFalse(u.own.exists())
        self.assertNotIn(TOKEN, u.text('dev/shm/xz-mods.log'))

    def test_not_this_protocol(self):
        u = self.on()
        good = TOKEN.encode()
        self.assertEqual(self.raw(u, b'GET / HTTP/1.1\r\nHost: x\r\n\r\n' + b' ' * 200, False), b'')
        self.assertEqual(self.raw(u, self.request(1, good, magic=b'XZDX')), b'')
        self.assertEqual(self.raw(u, self.request(1, good, version=2)), b'')
        self.assertEqual(self.raw(u, self.request(1, good)[:100]), b'')
        for bad in (self.request(1, good, flags=1), self.request(0, good), self.request(9, good), self.request(10, good), self.request(1, good, b'x'),
                    self.request(hw.OP, good, bytes(23)), self.request(hw.GET, good, length=256), self.request(hw.GET, good, length=1 << 63),
                    self.request(hw.OTA_PUT, good, length=(512 << 20) + 41), self.request(hw.OTA_APPLY, good, bytes(41))):
            answer = self.raw(u, bad, False)
            self.assertEqual(struct.unpack_from('<i', answer, 12)[0], -22, bad[:24])
        with u.bridge() as b:
            b.status()

    def test_silent_client(self):
        u = self.on()
        with socket.create_connection(('127.0.0.1', u.port), 10) as s:
            began = time.monotonic()
            self.assertEqual(s.recv(1), b'')
            self.assertLess(time.monotonic() - began, 5)

    def test_guessing_slows_down(self):
        u = self.on()
        began = time.monotonic()
        for _ in range(3):
            self.raw(u, self.request(1, b'wrong-token-wrong-token'))
        self.assertGreater(time.monotonic() - began, 1.4)

    def test_only_its_interface(self):
        """Bound to another interface, the same port does not answer here."""
        if not Path('/sys/class/net/eth0').exists():
            self.skipTest('no second interface')
        u = self.on(interface='eth0')
        with socket.socket() as s:
            self.assertNotEqual(s.connect_ex(('127.0.0.1', u.port)), 0)

    def test_only_its_subnet(self):
        import fcntl
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            address = struct.pack('<16sH2s4s8s', b'lo:7', socket.AF_INET, b'', socket.inet_aton('10.99.99.1'), b'')
            try:
                fcntl.ioctl(s, 0x8916, address)       # SIOCSIFADDR
            except PermissionError:
                self.skipTest('needs CAP_NET_ADMIN')
        u = self.on()
        b = hw.Bridge('10.99.99.1', TOKEN, u.port, 10)
        with self.assertRaises(OSError):
            b.status()                                # its source address is 10.99.99.1, lo's subnet is 127/8
        with u.bridge() as b:
            b.status()


class Commands(Case):
    def test_status(self):
        u = self.on()
        with u.bridge() as b:
            s = b.status()
        self.assertEqual((s['bridge'], s['pid'], s['stick'], s['interface_answers'], s['busy'], s['reload'], s['reload_running'], s['runtime']),
                         (1, u.process.pid, '/' + STICK, True, False, None, False, {'build': 'base'}))
        # The RAM filesystems a long set fills: free and whole size, in KiB.
        self.assertEqual(sorted(s['ram_kib']), ['shm', 'shm_free', 'tmp', 'tmp_free'])
        self.assertTrue(0 < s['ram_kib']['shm_free'] <= s['ram_kib']['shm'] and 0 < s['ram_kib']['tmp_free'] <= s['ram_kib']['tmp'], s['ram_kib'])

    def test_screen(self):
        u = self.on()
        want = b''.join(u.frame[(y + 480) * 1664 + 16:(y + 480) * 1664 + 1616] for y in range(480))
        with u.bridge() as b:
            self.assertEqual(b.screen(), want)
        for name in ('a.png', 'a.raw'):
            done = u.client('screenshot', name)
            self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual((u.root / 'a.raw').read_bytes(), want)
        import zlib
        data = (u.root / 'a.png').read_bytes()
        self.assertEqual(data[:33], b'\x89PNG\r\n\x1a\n' + struct.pack('>I', 13) + data[12:16] + struct.pack('>IIBBBBB', 800, 480, 8, 2, 0, 0, 0) + data[29:33])
        size, = struct.unpack_from('>I', data, 33)
        rows = zlib.decompress(data[41:41 + size])
        self.assertEqual(len(rows), 480 * 2401)
        w, = struct.unpack_from('<H', want, 2 * (800 * 100 + 7))
        self.assertEqual(rows[100 * 2401 + 1 + 21:][:3], bytes((w >> 11 << 3 | w >> 13, (w >> 5 & 63) << 2 | w >> 9 & 3, (w & 31) << 3 | w >> 2 & 7)))
        (u.root / 'dev/fb0').unlink()
        with u.bridge() as b:
            self.refused(-2, b.screen)
            b.status()                                # and goes on

    def test_buttons(self):
        u = self.on()
        self.assertEqual(u.client('press', 'play', '--deck', 1).returncode, 0)
        self.assertEqual(u.client('button', 'cue', '--deck', 2, '--shift').returncode, 0)
        self.assertEqual(u.client('press', 'browse', '--hold', 200).returncode, 0)
        self.assertEqual(u.client('turn', -3).returncode, 0)
        self.assertEqual(u.text('input.log').splitlines(), [
            'key 4101 0 1 0 00000000', 'key 4101 2 1 0 00000000',
            'key 4103 0 2 0 00000000', 'key 4102 0 2 0 00000000', 'key 4102 2 2 0 00000000', 'key 4103 2 2 0 00000000',
            'key 0209 0 0 0 00000000', 'key 0209 2 0 0 00000000',
            'key 4207 4 1 -3 00000000'])
        self.assertNotEqual(u.client('press', 'nonsense').returncode, 0)
        self.assertNotEqual(u.client('press', 'play').returncode, 0)

    def test_jog(self):
        u = self.on()
        self.assertEqual(u.client('jog', '--deck', 2, '--delta', -60, '--ms', 300, '--touch').returncode, 0)
        lines = u.text('input.log').splitlines()
        self.assertEqual((lines[0], lines[-1]), ('key 4306 0 2 0 00000000', 'key 4306 2 2 0 00000000'))
        self.assertGreater(len(lines), 10)
        self.assertEqual(set(lines[1:-1]), {'key 4305 4 2 -60 bf800000'})

    def test_tap(self):
        u = self.on()
        self.assertEqual(u.client('tap', 799, 479, '--hold', 120).returncode, 0)
        self.assertEqual(u.text('input.log'), 'touch 1 799 479\ntouch 0 0 0\n')
        with u.bridge() as b:
            for x, y, hold in ((800, 0, 50), (0, 480, 50), (0, 0, 0), (0, 0, 3001)):
                self.refused(-22, b.tap, x, y, hold)
            (u.root / 'finger').touch()
            self.refused(-16, b.tap, 5, 5)
        self.assertEqual(u.text('input.log'), 'touch 1 799 479\ntouch 0 0 0\n')

    def test_interface_does_not_answer(self):
        u = self.on()
        (u.root / 'frozen').touch()
        with u.bridge() as b:
            self.assertFalse(b.status()['interface_answers'])
            self.refused(-110, b.key, 0x4101, 0x10, 1)
            (u.root / 'frozen').unlink()
            time.sleep(0.1)
            self.assertEqual(u.text('input.log'), '')  # the refused press never comes late
            b.key(0x4101, 0x10, 1)
        self.assertEqual(len(u.text('input.log').splitlines()), 2)

    def test_logs(self):
        u = self.on()
        done = u.client('logs')
        self.assertEqual((done.returncode, done.stdout), (0, (u.stick / 'XZ_RUNTIME/session.txt').read_bytes()))
        self.assertIn(b'DEV_BRIDGE_LISTENING', u.client('logs', 'mods-log').stdout)
        with u.bridge() as b:
            self.refused(-2, b.get, 'crash-log', io.BytesIO())
            (u.root / 'dev/shm/xz-crash.log').touch()
            self.assertEqual(b.get('crash-log', io.BytesIO()), 0)

    def test_file_names(self):
        """Only the named logs and recordings; never the token, never a path."""
        u = self.on()
        (u.stick / 'PIONEER REC/REC001.WAV').symlink_to(u.stick / 'VJTOOLS/dev-bridge.token')
        (u.stick / 'PIONEER REC/secret.txt').write_text('x')
        with u.bridge() as b:
            for name in ('/etc/passwd', '../session', 'session/', 'dev-bridge.token', 'rec:usb1/sda1/secret.txt', 'rec:usb1/sda1/../VJTOOLS/dev-bridge.token',
                         'rec:usb1/../sda1/REC001.WAV', 'rec:usb3/sda1/REC001.WAV', 'rec:usb1/sda1/RECTMP.WAV', 'rec:usb1/sda1/', 'rec:usb1/' + 'a' * 60 + '/REC001.WAV',
                         'rec:usb1/sda1/secret.xztel', 'rec:usb1/sda1/REC001.xztel.txt', 'rec:usb1/sda1/REC001.WAV.xztel', 'rec:usb1/sda1/REC.xztel',
                         'rec:usb1/sda1/../REC001.xztel', 'session\0', 'rec:usb1//REC001.WAV'):
                with self.subTest(name=name):
                    self.refused(-22, b.get, name, io.BytesIO())
            (u.stick / 'PIONEER REC/REC001.xztel').symlink_to(u.stick / 'VJTOOLS/dev-bridge.token')
            for name in ('REC001.WAV', 'REC001.xztel'):
                self.refused(-40, b.get, 'rec:usb1/sda1/' + name, io.BytesIO())
            self.assertEqual(b.files(), [])

    def test_recordings(self):
        u = self.on()
        other = u.root / 'media/usb2/sdb1/PIONEER/REC'
        other.mkdir(parents=True)
        good, bad = u.stick / 'PIONEER REC/REC001.WAV', other / 'REC002.WAV'
        recording(good)
        recording(bad, hole=(50000, 300))
        (u.stick / 'PIONEER REC/RECTMP.WAV').write_bytes(b'x')
        os.utime(good, (1000, 1000))
        listed = json.loads(u.client('--json', 'download-rec', '--list').stdout)
        self.assertEqual([f['name'] for f in listed], ['rec:usb1/sda1/REC001.WAV', 'rec:usb2/sdb1/REC002.WAV'])
        done = u.client('download-rec', 'rec001.wav', '--check', '-o', 'got')
        self.assertEqual(done.returncode, 0, done.stderr + done.stdout)
        self.assertEqual((u.root / 'got/REC001.WAV').read_bytes(), good.read_bytes())
        done = u.client('--json', 'download-rec', '--check', '-o', 'got')     # the newest
        self.assertEqual(done.returncode, 1)
        report, = json.loads(done.stdout)
        self.assertEqual([h['ms'] for h in report['holes']], [6.8])
        self.assertEqual((u.root / 'got/REC002.WAV').read_bytes(), bad.read_bytes())
        self.assertFalse(list((u.root / 'got').glob('*.part')))

    def test_recovered(self):
        """An unfinished recording the mods kept (rec_rescue.c) is listed and can be fetched; nothing else of that kind."""
        u = self.on()
        kept = u.stick / 'PIONEER REC/RECOVERED01.WAV'
        recording(kept)
        for name in ('RECOVERED1.WAV', 'RECOVEREDxx.WAV', 'RECOVERED01.WAV.bak', 'RECOVERED.WAV'):
            (u.stick / 'PIONEER REC' / name).write_bytes(b'x')
        with u.bridge() as b:
            self.assertEqual([f['name'] for f in b.files()], ['rec:usb1/sda1/RECOVERED01.WAV'])
            sink = io.BytesIO()
            b.get('rec:usb1/sda1/RECOVERED01.WAV', sink)
            self.assertEqual(sink.getvalue(), kept.read_bytes())
            for name in ('rec:usb1/sda1/RECOVERED1.WAV', 'rec:usb1/sda1/RECOVEREDxx.WAV', 'rec:usb1/sda1/RECOVERED.WAV'):
                with self.assertRaises(hw.Refused):
                    b.get(name, io.BytesIO())

    def test_sidecar(self):
        """RECnnn.xztel is listed and served by name; the newest recording, --all and --check stay about sound."""
        u = self.on()
        sound, beside = u.stick / 'PIONEER REC/REC014.WAV', u.stick / 'PIONEER REC/REC014.xztel'
        recording(sound)
        beside.write_bytes(bytes(range(256)) * 700)
        (u.stick / 'PIONEER REC/REC015.xztel').write_bytes(b'alone')
        listed = json.loads(u.client('--json', 'download-rec', '--list').stdout)
        self.assertEqual([f['name'].rsplit('/', 1)[1] for f in listed], ['REC014.WAV', 'REC014.xztel', 'REC015.xztel'])
        for options in ((), ('--all',)):
            done = u.client('--json', 'download-rec', '--check', '-o', 'got', *options)
            self.assertEqual((done.returncode, [r['file'] for r in json.loads(done.stdout)]), (0, ['got/REC014.WAV']), done.stderr)
        done = u.client('download-rec', 'rec014.xztel', '--check', '-o', 'got')
        self.assertEqual((done.returncode, done.stdout.strip()), (0, b'got/REC014.xztel'), done.stderr)
        self.assertEqual((u.root / 'got/REC014.xztel').read_bytes(), beside.read_bytes())

    def test_newest_recording(self):
        """By number. The unit's clock starts at the same time at every power-on, so REC006 of a long evening can look
        newer than REC012 of the next."""
        u = self.on()
        other = u.root / 'media/usb2/sdb1/PIONEER REC'
        other.mkdir(parents=True)
        for path, modified in ((u.stick / 'PIONEER REC/REC006.WAV', 9000), (u.stick / 'PIONEER REC/REC012.WAV', 1000),
                               (other / 'rec012.wav', 2000), (other / 'REC009.WAV', 8000)):
            path.write_bytes(str(path).encode())
            os.utime(path, (modified, modified))
        done = u.client('--json', 'download-rec', '-o', 'got')
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual([p.read_bytes() for p in (u.root / 'got').iterdir()], [str(other / 'rec012.wav').encode()])
        (other / 'rec012.wav').unlink()
        self.assertEqual(json.loads(u.client('--json', 'download-rec', '-o', 'got').stdout)[0]['file'], 'got/REC012.WAV')
        listed = json.loads(u.client('--json', 'download-rec', '--list').stdout)
        self.assertEqual([f['name'].rsplit('/', 1)[1] for f in listed], ['REC006.WAV', 'REC009.WAV', 'REC012.WAV'])

    def test_self_test(self):
        u = self.on()
        done = u.client('self-test')
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertEqual(done.stdout.count(b'PASS'), 6)
        self.assertEqual(u.text('input.log'), '')
        (u.root / 'frozen').touch()
        self.assertEqual(u.client('self-test').returncode, 1)

    def test_wrong_token_message(self):
        u = self.on()
        done = u.client('status', token='another-token-altogether')
        self.assertEqual((done.returncode, done.stderr.strip()), (1, b'The token was not accepted.'))

    def session(self, kind):
        """A whole session, uploads and errors included, in the linked builds; then an orderly stop in mid-request."""
        u = self.on(kind=kind)
        self.assertEqual(u.client('press', 'play', '--deck', 1).returncode, 0)
        self.assertEqual(u.client('jog', '--deck', 1, '--delta', 5, '--ms', 100).returncode, 0)
        self.assertEqual(u.client('self-test').returncode, 0)
        with u.bridge() as b:
            b.tap(1, 2)
            b.files()
            self.assertEqual(b.status()['busy'], False)
            sha = b.upload(library('uploaded'), hw.LIBRARY)
            self.refused(-2, b.apply, hw.LIBRARY, bytes(32))
            (u.root / 'playing').touch()
            self.refused(-16, b.apply, hw.LIBRARY, sha)
            b.sock.sendall(b'XZDV')
            self.assertEqual(u.end(), 0, u.text('stderr'))
        self.assertEqual(u.text('stderr'), '')

    def test_asan(self):
        self.session('asan')

    def test_tsan(self):
        self.session('tsan')


def recording(path, hole=None, click=None, repeat=None, level=9000, seconds=3):
    import array
    import math
    pcm = array.array('h', (int(level * math.sin(n * 2 * math.pi * f / 44100)) for n in range(44100 * seconds) for f in (220, 331)))
    if hole:
        pcm[2 * hole[0]:2 * sum(hole)] = array.array('h', bytes(4 * hole[1]))
    if click:
        pcm[2 * click] = 20000 if pcm[2 * click] < 0 else -20000
    if repeat:
        for n in range(repeat, repeat + 640):
            pcm[2 * n:2 * n + 2] = pcm[2 * (n - 128):2 * (n - 128) + 2]
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(44100); w.writeframes(pcm.tobytes())


class Ears(unittest.TestCase):
    """check_recording: each fault found where it is, and none in clean sound."""

    def check(self, **fault):
        with tempfile.TemporaryDirectory(dir=folder) as place:
            path = Path(place) / 'REC001.WAV'
            recording(path, **fault)
            return hw.check_recording(path)

    def test_clean(self):
        r = self.check()
        self.assertTrue(r['ok'], r)
        self.assertAlmostEqual(r['rms_dbfs'], -14.2, delta=0.1)
        self.assertAlmostEqual(r['peak_dbfs'], -11.2, delta=0.1)

    def test_hole(self):
        r = self.check(hole=(66150, 441))
        self.assertEqual((r['ok'], r['holes'], r['clicks']), (False, [{'at': 1.5, 'ms': 10.0}], []))

    def test_click(self):
        r = self.check(click=44100)
        self.assertFalse(r['ok'])
        self.assertTrue(r['clicks'] and all(abs(c - 1) < 0.001 for c in r['clicks']), r)

    def test_repeat(self):
        r = self.check(repeat=64 * 700)
        self.assertEqual((r['ok'], len(r['repeats'])), (False, 1), r)

    def test_repeat_between_block_edges(self):
        for at in (64 * 700 + 17, 64 * 700 + 41):
            r = self.check(repeat=at)
            self.assertEqual((r['ok'], len(r['repeats'])), (False, 1), r)
            self.assertAlmostEqual(r['repeats'][0]['at'], (at - 128) / 44100, delta=.001)

    def test_installed_alone(self):
        """The one file, copied to a folder of its own, still checks recordings."""
        with tempfile.TemporaryDirectory(dir=folder) as place:
            place = Path(place)
            (place / 'bin').mkdir()
            shutil.copy2(CLIENT, place / 'bin')
            recording(place / 'good.wav')
            recording(place / 'bad.wav', repeat=64 * 700)
            for name, code, word in (('good.wav', 0, b' 0 repeats'), ('bad.wav', 1, b' 1 repeats')):
                done = subprocess.run([sys.executable, '-I', str(place / 'bin' / CLIENT.name), 'check-rec', name], capture_output=True, cwd=place)
                self.assertEqual((done.returncode, word in done.stdout), (code, True), done.stderr + done.stdout)

    def test_same_as_check_recording_gaps(self):
        import inspect
        import check_recording_gaps as original
        for name in ('frames', 'gaps'):
            self.assertEqual(inspect.getsource(getattr(hw, name)), inspect.getsource(getattr(original, name)))
        for name in ('RING', 'BLOCK', 'LOOP', 'PAGE', 'SURE'):
            self.assertEqual(getattr(hw, name), getattr(original, name))

    def test_silence(self):
        r = self.check(level=0)
        self.assertEqual((r['ok'], r['rms_dbfs']), (False, None))


class Stems(Case):
    """Raw four-stem sets onto a stick (XZ_DEV_STEMS_PUT): new files of XZ_STEMS only."""
    SET = '0c028d37161033f9'

    def sets(self):
        local = Path(folder) / f'sets-{self.id()}-{time.monotonic_ns()}' / 'XZ_STEMS'
        (local / self.SET).mkdir(parents=True)
        (local / 'index.json').write_bytes(b'{"schema":"xz-raw4-index/1"}')
        (local / '.xz-mods.lock').write_bytes(b'0')
        (local / self.SET / 'stem-drums.s16le.pgz').write_bytes(os.urandom(300000))
        (local / self.SET / 'xz-raw4.json').write_bytes(b'{}')
        return local

    def put(self, b, name, data=b'data', sha=None):
        return b.request(hw.STEMS_PUT, name.encode().ljust(96, b'\0') + (sha or hashlib.sha256(data).digest()) + data)

    def test_stage(self):
        u = self.on()
        stick, local = u.root / STICK, self.sets()
        with u.bridge() as b:
            self.assertIn('usb1/sda1', b.sticks())
        done = u.client('stage-stems', str(local), '--stick', 'usb1/sda1')
        self.assertEqual(done.returncode, 0, done.stderr)
        for name in ('index.json', f'{self.SET}/stem-drums.s16le.pgz', f'{self.SET}/xz-raw4.json'):
            self.assertEqual((stick / 'XZ_STEMS' / name).read_bytes(), (local / name).read_bytes())
        self.assertFalse(list((stick / 'XZ_STEMS').rglob('*.part')) + list((stick / 'XZ_STEMS').rglob('.xz*')))
        # Again: everything is there, nothing is sent, and another index is not taken for this one.
        self.assertEqual(u.client('stage-stems', str(local), '--stick', 'usb1/sda1').returncode, 0)

    def test_names(self):
        u = self.on()
        with u.bridge() as b:
            for name in ('usb1/sda1/../autoexec.bin', 'usb1/sda1/x.json', 'usb1/sda1/index.json/a', 'usb3/sda1/index.json', 'usb1/../index.json',
                         f'usb1/sda1/{self.SET}', f'usb1/sda1/{self.SET}/', f'usb1/sda1/{self.SET}/../../autoexec.bin', f'usb1/sda1/{self.SET}/.x',
                         f'usb1/sda1/{self.SET}/a/b', 'usb1/sda1/0C028D37161033F9/a', 'usb1/sda1/CONTENTS/a', '/etc/passwd', ''):
                self.refused(-22, self.put, b, name)
            self.refused(-19, self.put, b, 'usb2/nostick/index.json')
        self.assertFalse((u.root / STICK / 'XZ_STEMS').exists())

    def test_never_replaces(self):
        u = self.on()
        stick = u.root / STICK
        with u.bridge() as b:
            self.put(b, 'usb1/sda1/index.json', b'first')
            self.refused(-17, self.put, b, 'usb1/sda1/index.json', b'second')
            self.refused(-74, self.put, b, f'usb1/sda1/{self.SET}/a.pgz', b'data', bytes(32))
        self.assertEqual((stick / 'XZ_STEMS/index.json').read_bytes(), b'first')
        self.assertEqual(list((stick / 'XZ_STEMS' / self.SET).iterdir()), [])
        # A different index on the stick: the client says so instead of adding sets nothing points to.
        done = u.client('stage-stems', str(self.sets()), '--stick', 'usb1/sda1')
        self.assertEqual(done.returncode, 1)
        self.assertIn(b'index.json', done.stderr)

    def test_not_while_playing(self):
        u = self.on()
        (u.root / 'playing').touch()
        with u.bridge() as b:
            self.refused(-16, self.put, b, 'usb1/sda1/index.json')
        self.assertFalse((u.root / STICK / 'XZ_STEMS').exists())

    def test_links(self):
        u = self.on()
        elsewhere = u.root / 'elsewhere'
        elsewhere.mkdir()
        (u.root / STICK / 'XZ_STEMS').symlink_to(elsewhere)
        with u.bridge() as b:
            self.refused(-20, self.put, b, 'usb1/sda1/index.json')
        self.assertEqual(list(elsewhere.iterdir()), [])


class Reload(Case):
    def upload(self, u, build, fault=0, *options):
        return u.client('--json', 'ota-reload', library(build, fault), '--any-library', '--wait', 30, *options)

    def running(self, u, build):
        """Exactly one player, that build, answering."""
        pid, = u.pids()
        with u.bridge() as b:
            s = b.status()
        self.assertEqual((s['pid'], s['runtime']['build'], s['interface_answers'], s['reload_running']), (pid, build, True, False))
        return s

    def test_library(self):
        u = self.on(deaf=True)
        old = u.process.pid
        (u.root / 'tmp/xz_rbp.log').write_text('what an earlier player printed\n')
        done = self.upload(u, 'second')
        self.assertEqual(done.returncode, 0, done.stderr + done.stdout + u.text('dev/shm/xz-dev-bridge/reload.log').encode())
        self.assertEqual(json.loads(done.stdout)['state'], 'ok')
        self.assertIsNotNone(u.process.poll())
        self.assertNotEqual(self.running(u, 'second')['pid'], old)
        self.assertEqual(u.ram.read_bytes(), library('second').read_bytes())
        first, second = u.text('starts.log').splitlines()
        if subprocess.run(['nice', '-n', '-1', 'true'], capture_output=True).stderr:
            print('NOTE no CAP_SYS_NICE here, which the player has: its priority is not checked')
            second = second.replace('nice=10', 'nice=0')
        # As the loader starts it: same arguments, normal priority, every core, none of the old player's open files.
        self.assertEqual(second.split(' ', 1)[1], first.split(' ', 1)[1].replace('inherited=1', 'inherited=0').replace('signals=0/10201', 'signals=0/0'))
        self.assertIn('signals=0/10201', first)
        self.assertIn('inherited=1', first)
        self.assertIn('nice=0', second)
        self.assertIn('args=-r -h two words', second)
        self.assertEqual(u.text('edb.log'), 'start\n')
        self.assertIn('DEV_RELOAD: ok', u.text(STICK + '/XZ_RUNTIME/session.txt'))
        self.assertFalse((u.own / 'pending').exists() or (u.own / 'previous.so').exists() or (u.own / 'next.so').exists())
        # What the player prints is not kept (it would fill /tmp over a long set), and an older file is gone.
        self.assertFalse((u.root / 'tmp/xz_rbp.log').exists())
        (u.root / STICK / 'XZ_RUNTIME/keep-player-log').touch()   # unless the stick asks for it
        done = self.upload(u, 'third')                # and once more, from the reloaded player
        self.assertEqual(done.returncode, 0, done.stderr)
        self.running(u, 'third')
        self.assertTrue((u.root / 'tmp/xz_rbp.log').exists())

    def rolls_back(self, fault):
        u = self.on(health=4)
        done = self.upload(u, 'bad', fault)
        self.assertEqual((done.returncode, json.loads(done.stdout)['state']), (1, 'rolled-back'), done.stderr)
        self.running(u, 'base')
        self.assertEqual(u.ram.read_bytes(), library().read_bytes())

    def test_library_that_dies_at_start(self):
        self.rolls_back(1)

    def test_library_that_never_answers(self):
        self.rolls_back(2)

    def test_library_that_dies_after_its_first_answer(self):
        self.rolls_back(3)

    def supervisor(self, u):
        """An upload under way: the supervisor and the process of its own in which it works."""
        with u.bridge() as b:
            self.assertFalse(b.status()['reload_running'])
            pid = b.apply(hw.LIBRARY, b.upload(library('mute', 2), hw.LIBRARY))['supervisor']
        def worker():
            for name in os.listdir('/proc'):
                try:
                    if name.isdigit() and Path(f'/proc/{name}/stat').read_text().rsplit(') ', 1)[1].split()[1] == str(pid):
                        if b'reload.sh' in Path(f'/proc/{name}/cmdline').read_bytes():
                            return int(name)
                except OSError:
                    pass
        u.wait(worker, 'the supervisor to work')
        return pid, worker()

    def told(self, u, text):
        for name in ('dev/shm/xz-dev-bridge/reload.log', STICK + '/XZ_RUNTIME/session.txt'):
            self.assertIn(text, u.text(name))

    def test_supervisor_that_never_begins(self):
        """BUG 2 of the first live test: the child ends with 127, posix_spawn says 0, and nobody ever heard of it."""
        u = self.on()
        (u.root / 'no-shell').touch()
        done = self.upload(u, 'second')
        self.assertEqual(done.returncode, 1)
        self.assertIn(b'before its first line (exit status 127); the player was not touched', done.stderr)
        self.told(u, 'failed: the supervisor ended before its first line (exit status 127)')
        s = self.running(u, 'base')
        self.assertEqual((s['pid'], s['reload']['state']), (u.process.pid, 'failed'))
        (u.root / 'no-shell').unlink()
        self.assertEqual(self.upload(u, 'second').returncode, 0)      # and nothing is stuck
        self.running(u, 'second')

    def test_supervisor_that_never_begins_unseen(self):
        """The same when the player ignores SIGCHLD."""
        u = self.on(deaf=True)
        (u.root / 'no-shell').touch()
        done = self.upload(u, 'second')
        self.assertIn(b'before its first line (exit status unknown); the player was not touched', done.stderr)
        self.assertEqual(self.running(u, 'base')['pid'], u.process.pid)

    def test_shell_errors_reach_the_log(self):
        u = self.on()
        (u.own / 'result.next').mkdir(parents=True)                   # the script cannot write its result
        u.own.chmod(0o700)
        with u.bridge() as b:
            b.apply(hw.LIBRARY, b.upload(library('second'), hw.LIBRARY))
        u.wait(lambda: 'result.next' in u.text('dev/shm/xz-dev-bridge/reload.log'), 'the shell\'s own message', 10)

    def test_client_against_an_old_build(self):
        """17ca62f0 answered with a supervisor's pid and then nothing: the client says so, and does not wait for minutes."""
        class Old:
            status = staticmethod(lambda: {'pid': 7, 'reload': None, 'reload_running': False})
            upload = staticmethod(lambda path, kind: bytes(32))
            apply = staticmethod(lambda kind, sha, force: {'reload': 5, 'supervisor': 8})
            close = staticmethod(lambda: None)
        args = hw.parser().parse_args(['ota-reload', str(library('second')), '--any-library'])
        said, began = io.StringIO(), time.monotonic()
        with contextlib.redirect_stderr(said):
            self.assertEqual(args.run(Old, args), 1)
        self.assertLess(time.monotonic() - began, 10)
        self.assertIn('The reload never began', said.getvalue())

    def test_supervisor_killed_before_it_acts(self):
        u = self.on()
        pid, _ = self.supervisor(u)
        os.killpg(pid, signal.SIGKILL)                                # all of it: it has a group of its own
        u.wait(lambda: 'cut off (signal 9)' in u.text('dev/shm/xz-dev-bridge/reload.log'), 'the player to notice, without a client')
        self.told(u, 'failed: the supervisor was cut off')
        s = self.running(u, 'base')
        self.assertEqual((s['pid'], s['reload']['state'], s['reload']['kind']), (u.process.pid, 'failed', 'library'))

    def test_worker_killed_without_a_player(self):
        """The part that works dies between two players: the other part restores the previous build."""
        u = self.on(health=20)
        _, worker = self.supervisor(u)
        u.wait(lambda: len(u.text('starts.log').splitlines()) == 2, 'the new player')
        time.sleep(0.3)
        for pid in (*u.pids(), worker):
            os.kill(pid, signal.SIGKILL)
        u.wait(lambda: 'rolled-back' in u.text('dev/shm/xz-dev-bridge/result.json') and not (u.own / 'pending').exists(), 'the previous build')
        self.told(u, 'the reload was cut off with status 137')
        self.running(u, 'base')
        self.assertEqual(u.ram.read_bytes(), library().read_bytes())

    def test_worker_killed_beside_a_player(self):
        u = self.on(health=20)
        _, worker = self.supervisor(u)
        u.wait(lambda: len(u.text('starts.log').splitlines()) == 2, 'the new player')
        time.sleep(0.3)
        player = u.pids()
        os.kill(worker, signal.SIGKILL)
        u.wait(lambda: '"failed"' in u.text('dev/shm/xz-dev-bridge/result.json') and not (u.own / 'pending').exists(), 'the verdict')
        self.told(u, 'failed: the reload was cut off; the player that runs was left alone')
        self.assertEqual(u.pids(), player)

    def test_nothing_restarts_on_a_bad_upload(self):
        u = self.on()
        data = library('second').read_bytes()
        with u.bridge() as b:
            head = struct.pack('<II', 1, 0)
            wrong = bytes(32)
            self.refused(-74, b.request, hw.OTA_PUT, head + wrong + data)
            self.refused(-2, b.apply, hw.LIBRARY, wrong)
            text = b'#!/bin/sh\n' * 1000
            sha = hashlib.sha256(text).digest()
            self.refused(-8, b.request, hw.OTA_PUT, head + sha + text)
            self.refused(-2, b.apply, hw.LIBRARY, sha)
            self.refused(-27, b.request, hw.OTA_PUT, head + sha + b'short')
            self.refused(-22, b.request, hw.OTA_PUT, struct.pack('<II', 3, 0) + sha + text)
            image = b'i' * 5001
            self.refused(-27, b.request, hw.OTA_PUT, struct.pack('<II', 2, 0) + hashlib.sha256(image).digest() + image)
            # Cut off in the middle: nothing staged, and the next client is served.
            b.connect()
            b.sock.sendall(struct.pack('<4sHHIIQ', b'XZDV', 1, hw.OTA_PUT, 5, 0, 40 + len(data)) + TOKEN.encode().ljust(128, b'\0') +
                           head + hashlib.sha256(data).digest() + data[:9000])
            b.close()
            self.refused(-2, b.apply, hw.LIBRARY, hashlib.sha256(data).digest())
            # Changed in RAM after the upload.
            sha = b.upload(library('second'), hw.LIBRARY)
            with (u.own / 'next.so').open('r+b') as f:
                f.seek(4000)
                f.write(b'changed')
            self.refused(-5, b.apply, hw.LIBRARY, sha)
        time.sleep(1.5)
        self.assertIsNone(u.process.poll())
        self.assertEqual(self.running(u, 'base')['pid'], u.process.pid)
        self.assertFalse(list(u.own.glob('*.part')))

    def test_not_while_playing(self):
        u = self.on()
        (u.root / 'playing').touch()
        done = self.upload(u, 'second')
        self.assertEqual(done.returncode, 1)
        self.assertIn(b'a deck plays', done.stderr)
        self.assertIsNone(u.process.poll())
        self.assertEqual(self.upload(u, 'second', 0, '--force').returncode, 0)
        self.running(u, 'second')

    def test_one_at_a_time(self):
        u = self.on()
        with u.bridge() as b:
            sha = b.upload(library('second'), hw.LIBRARY)
            b.apply(hw.LIBRARY, sha)
            self.refused(-16, b.upload, library('third'), hw.LIBRARY)
        u.wait(lambda: '"ok"' in u.text('dev/shm/xz-dev-bridge/result.json'), 'the reload')

    def image(self, u, name, build, fault=0, broken=False):
        """An autoexec.bin for the test's losetup and mount: a tar file of whole 512-byte blocks."""
        path = u.root / name
        with tarfile.open(path, 'w') as tar:
            loader = LOADER.replace('ROOT', str(u.root)).encode()
            info = tarfile.TarInfo('autoexec.sh')
            info.size = len(loader)
            tar.addfile(info, io.BytesIO(loader))
            tar.add(library(build, fault), 'libxz-mods.so')
            if broken:
                tar.addfile(tarfile.TarInfo('broken'))
        return path

    def test_image(self):
        u = self.on()
        self.image(u, f'{STICK}/autoexec.bin', 'base')
        before = (u.stick / 'autoexec.bin').read_bytes()
        new = self.image(u, 'autoexec-new.bin', 'second')
        done = u.client('--json', 'ota-reload', new, '--wait', 90)
        self.assertEqual(done.returncode, 0, done.stderr + u.text('dev/shm/xz-dev-bridge/reload.log').encode())
        self.running(u, 'second')
        self.assertEqual((u.stick / 'autoexec.bin').read_bytes(), new.read_bytes())
        self.assertEqual((u.stick / 'autoexec.bin.xzdev-prev').read_bytes(), before)
        self.assertEqual(u.text('starts.log').splitlines()[-1].split('args=')[1], '-r -h two words')

    def image_rolls_back(self, **options):
        u = self.on()
        self.image(u, f'{STICK}/autoexec.bin', 'base')
        before = (u.stick / 'autoexec.bin').read_bytes()
        done = u.client('--json', 'ota-reload', self.image(u, 'autoexec-new.bin', 'bad', **options), '--wait', 35)
        self.assertEqual((done.returncode, json.loads(done.stdout)['state']), (1, 'rolled-back'), done.stderr)
        self.running(u, 'base')
        self.assertEqual((u.stick / 'autoexec.bin').read_bytes(), before)

    def test_image_whose_player_dies(self):
        self.image_rolls_back(fault=1)

    def test_image_whose_loader_fails(self):
        self.image_rolls_back(broken=True)

    @staticmethod
    def fake_auto_bridge_binary(version='v1'):
        target = Path(folder) / f'fake-auto-bridge-{version}'
        if not target.exists():
            src = target.with_name(f'{target.name}.{os.getpid()}.c')
            part = target.with_name(f'{target.name}.{os.getpid()}')
            src.write_text(r'''
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static volatile sig_atomic_t stopping;
static void on_sig(int s) { (void)s; stopping = 1; }
static void write_str(const char *path, const char *s) {
    FILE *f = fopen(path, "w");
    if (f) { fputs(s, f); fclose(f); }
}
static void append_log(const char *path, const char *kind, long target) {
    FILE *f = fopen(path, "a");
    if (f) { fprintf(f, "%s %ld %s\n", kind, target, BRIDGE_VER); fclose(f); }
}
int main(int argc, char **argv) {
    if (argc != 3 || strcmp(argv[1], "--run")) return 2;
    long target = strtol(argv[2], NULL, 10);
    if (target <= 0) return 2;
    char exe[512] = {0};
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) return 1;
    char *tail = strstr(exe, "/dev/shm/xz-auto-4bb9db00a2ab/");
    if (!tail) return 1;
    *tail = 0;
    char run[600], mod_parent[600], mod[600], log[600], pid_file[600], handoff[600], stop_file[600], node[600], status[600];
    snprintf(run, sizeof run, "%s/dev/shm/xz-four-deck", exe);
    snprintf(mod_parent, sizeof mod_parent, "%s/sys/module", exe);
    snprintf(mod, sizeof mod, "%s/sys/module/xz_hub_depth", exe);
    snprintf(log, sizeof log, "%s/four-deck.log", exe);
    snprintf(pid_file, sizeof pid_file, "%s/bridge.pid", run);
    snprintf(handoff, sizeof handoff, "%s/handoff", run);
    snprintf(stop_file, sizeof stop_file, "%s/stop", run);
    snprintf(node, sizeof node, "%s/usb-audio", run);
    snprintf(status, sizeof status, "%s/status", run);
    mkdir(run, 0700);
    FILE *pf = fopen(pid_file, "r");
    if (pf) {
        long owner = 0;
        if (fscanf(pf, "%ld", &owner) == 1 && owner > 0 && owner != (long)getpid() && kill((pid_t)owner, 0) == 0) {
            fclose(pf);
            puts("ALREADY_OWNED; no changes");
            append_log(log, "refused-already-owned", target);
            return 2;
        }
        fclose(pf);
    }
    if (access(mod, F_OK) == 0) {
        if (access(handoff, F_OK) != 0) {
            write_str(status, "TERMINATED_FOREIGN_MODULE");
            append_log(log, "refused-foreign-module", target);
            return 1;
        }
        unlink(handoff);
        append_log(log, "adopted", target);
    } else {
        unlink(handoff);
        char sys_dir[600];
        snprintf(sys_dir, sizeof sys_dir, "%s/sys", exe);
        mkdir(sys_dir, 0755);
        mkdir(mod_parent, 0755);
        mkdir(mod, 0755);
        append_log(log, "insmod", target);
    }
    signal(SIGTERM, on_sig); signal(SIGINT, on_sig); signal(SIGHUP, on_sig);
    char self_pid[32];
    snprintf(self_pid, sizeof self_pid, "%d\n", (int)getpid());
    write_str(pid_file, self_pid);
    write_str(node, "");
    write_str(status, "READY_CH3_CH4");
    append_log(log, "ready", target);
    while (!stopping && access(stop_file, F_OK) != 0 && access(handoff, F_OK) != 0 && kill((pid_t)target, 0) == 0)
        usleep(30000);
    unlink(node);
    if (access(mod, F_OK) == 0) {
        if (access(handoff, F_OK) != 0) {
            write_str(status, "STOP_PENDING_DISCONNECT; module retained, no force unload");
            append_log(log, "pending-disconnect", target);
            while (access(mod, F_OK) == 0 && access(handoff, F_OK) != 0)
                usleep(30000);
        }
        if (access(mod, F_OK) == 0 && access(handoff, F_OK) == 0) {
            append_log(log, "handoff-retained", target);
        } else {
            unlink(handoff);
            rmdir(mod);
        }
    } else {
        unlink(handoff);
    }
    write_str(status, "STOPPED");
    unlink(pid_file);
    return 0;
}
''')
            gcc('-std=gnu11', '-O1', f'-DBRIDGE_VER="{version}"', src, '-o', part)
            src.unlink(missing_ok=True)
            part.replace(target)
        return target

    def setup_four_deck_bridge(self, u, version='v1'):
        """Stand-in ELF xz-auto-bridge modelling bridge.c's owner lock, retained xz_hub_depth module, and STOP_PENDING_DISCONNECT."""
        auto_root = u.root / 'dev/shm/xz-auto-4bb9db00a2ab'
        four_deck = u.root / 'dev/shm/xz-four-deck'
        module = u.root / 'sys/module/xz_hub_depth'
        auto_root.mkdir(parents=True, exist_ok=True)
        four_deck.mkdir(parents=True, exist_ok=True)
        detach = auto_root / 'detach'
        detach.write_text('#!/bin/sh\n"$@" </dev/null >/dev/null 2>&1 &\nexit 0\n')
        detach.chmod(0o700)
        helper = auto_root / 'xz-auto-bridge'
        shutil.copy2(self.fake_auto_bridge_binary(version), helper)
        helper.chmod(0o700)
        (auto_root / 'xz_hub_depth.ko').write_bytes(b'ko-module')
        return helper, detach, four_deck, module

    def launch_four_deck_bridge(self, u, pid):
        auto_root = u.root / 'dev/shm/xz-auto-4bb9db00a2ab'
        run_sh = auto_root / 'run.sh'
        run_sh.write_text(f'#!/bin/sh\nexec {auto_root}/xz-auto-bridge --run {pid} > {auto_root}/launch.log 2>&1\n')
        run_sh.chmod(0o700)
        subprocess.run([str(auto_root / 'detach'), str(run_sh)], check=True)
        u.wait(lambda: f'ready {pid} ' in u.text('four-deck.log'), f'four-deck bridge ready for {pid}', 10)

    def test_four_deck_bridge_handoff(self):
        """OTA library and image reloads bring Decks 3/4 right back online without unplugging the loopback cable."""
        u = self.on()
        first_pid = u.process.pid
        helper_v1, detach, four_deck, module = self.setup_four_deck_bridge(u, 'v1')
        self.addCleanup(lambda: [os.kill(int(p), signal.SIGKILL) for p in [u.text('dev/shm/xz-four-deck/bridge.pid').strip()] if p.isdigit() and Path(f'/proc/{p}').exists()])
        self.launch_four_deck_bridge(u, first_pid)
        self.assertTrue((four_deck / 'usb-audio').exists() and module.is_dir())

        # 1. Library OTA reload with active Decks 3/4 bridge and cable still plugged in.
        done = self.upload(u, 'second')
        self.assertEqual(done.returncode, 0, done.stderr + done.stdout + u.text('dev/shm/xz-dev-bridge/reload.log').encode())
        second_pid = self.running(u, 'second')['pid']
        self.assertNotEqual(second_pid, first_pid)
        u.wait(lambda: f'ready {second_pid} v1' in u.text('four-deck.log'), 'four-deck bridge handoff after library reload', 10)
        self.assertIn(f'handoff-retained {first_pid} v1', u.text('four-deck.log'))
        self.assertIn(f'adopted {second_pid} v1', u.text('four-deck.log'))
        self.assertNotIn('refused-', u.text('four-deck.log'))
        self.assertTrue((four_deck / 'usb-audio').exists() and module.is_dir())
        self.assertEqual(u.text('dev/shm/xz-four-deck/status'), 'READY_CH3_CH4')

        # 2. Image OTA reload bundling an updated v2 xz-auto-bridge (new MD5 over pre-existing RAM v1 binary)
        #    AND exercising orchestrator.sh's real stage_auto_bridge + start_auto_bridge dead-player owner handoff.
        self.image(u, f'{STICK}/autoexec.bin', 'second')
        v2_bytes = self.fake_auto_bridge_binary('v2').read_bytes()
        ko_bytes = b'ko-module'
        detach_bytes = detach.read_bytes()
        md5 = lambda data: hashlib.md5(data).hexdigest()
        orch = (mods.parent / 'vendor/tools/xz_runtime/orchestrator.sh').read_text(encoding='utf-8')
        auto_block = orch.split('# PRIVATE_AUTO_BRIDGE_BEGIN\n', 1)[1].split('# PRIVATE_AUTO_BRIDGE_END', 1)[0]
        rbp_gone_block = 'rbp_pid_gone() {' + orch.split('rbp_pid_gone() {', 1)[1].split('\nlive_player()', 1)[0]
        auto_block = (auto_block
                      .replace('/dev/shm', f'{u.root}/dev/shm')
                      .replace('ff09ae2a229793f4b552e57d3e9a87ae', md5(v2_bytes))
                      .replace('5758787588f11479dbcca905f294ea69', md5(ko_bytes))
                      .replace('ba080b47a9a12ec4dc11eb37807b0533', md5(detach_bytes)))
        image_loader = (
            '#!/bin/sh\n'
            '[ -f "$1/autoexec.bin" ] || exit 1\n'
            'PAYLOAD_ROOT="$PWD"\n'
            'file_md5() { md5sum "$1" 2>/dev/null | cut -d" " -f1; }\n'
            'nap_200ms() { sleep 0.05; }\n'
            f'log() {{ echo "$1" >> "{u.root}/orch-auto.log"; }}\n'
            + rbp_gone_block + '\n' + auto_block + '\n'
            'stage_auto_bridge || exit 1\n'
            f'cp ./libxz-mods.so "{u.root}/dev/shm/libxz-mods.so.next" && mv -f "{u.root}/dev/shm/libxz-mods.so.next" "{u.root}/dev/shm/libxz-mods.so" || exit 1\n'
            f'[ -f "{u.root}/root/pdj/rbp.elf" ] || mv "{u.root}/root/pdj/rbp" "{u.root}/root/pdj/rbp.elf"\n'
            f'cat > "{u.root}/root/pdj/rbp.new" <<\'WRAP\'\n'
            '#!/bin/sh\n'
            f'mv -f "{u.root}/root/pdj/rbp.elf" "{u.root}/root/pdj/rbp"\n'
            'wrap_pid=$$\n'
            f'( sleep 0.2; PAYLOAD_ROOT="{u.root}/staged-pay"; '
            'file_md5() { md5sum "$1" 2>/dev/null | cut -d" " -f1; }; '
            'nap_200ms() { sleep 0.05; }; '
            f'log() {{ echo "$1" >> "{u.root}/orch-auto.log"; }}; '
            + rbp_gone_block + '\n' + auto_block + '\n'
            'start_auto_bridge "$wrap_pid" || echo "START_AUTO_BRIDGE_FAILED" >> "' + f'{u.root}/orch-auto.log' + '" ) </dev/null >/dev/null 2>&1 &\n'
            f'export LD_PRELOAD="{u.root}/dev/shm/libxz-mods.so" XZ_MODS_USB="/{STICK}"\n'
            'exec ./rbp "$@"\n'
            'WRAP\n'
            f'chmod 755 "{u.root}/root/pdj/rbp.new" && mv -f "{u.root}/root/pdj/rbp.new" "{u.root}/root/pdj/rbp"\n'
            # Also leave a live helper running for a dead player PID (999999) right after staging so start_auto_bridge
            # must hand off from it rather than failing with "another owner exists; startup refused".
            f'"{u.root}/dev/shm/xz-auto-4bb9db00a2ab/detach" /bin/sh -c '
            f'\'exec "{u.root}/dev/shm/xz-auto-4bb9db00a2ab/xz-auto-bridge" --run 999999\'\n'
            'i=0; while [ ! -f "' + f'{four_deck}/bridge.pid' + '" ] && [ "$i" -lt 40 ]; do sleep 0.05; i=$((i + 1)); done\n'
            f'echo image > "{u.root}/tmp/xz_mod_applied"\n'
        ).encode()
        staged_pay = u.root / 'staged-pay/tools/auto-bridge'
        staged_pay.mkdir(parents=True)
        (staged_pay / 'xz-auto-bridge').write_bytes(v2_bytes)
        (staged_pay / 'xz_hub_depth.ko').write_bytes(ko_bytes)
        (staged_pay / 'detach').write_bytes(detach_bytes)
        new_img = u.root / 'autoexec-v2.bin'
        with tarfile.open(new_img, 'w') as tar:
            for rel, data in (('autoexec.sh', image_loader),
                              ('tools/auto-bridge/xz-auto-bridge', v2_bytes),
                              ('tools/auto-bridge/xz_hub_depth.ko', ko_bytes),
                              ('tools/auto-bridge/detach', detach_bytes)):
                info = tarfile.TarInfo(rel)
                info.size = len(data)
                info.mode = 0o755
                tar.addfile(info, io.BytesIO(data))
            tar.add(library('third'), 'libxz-mods.so')
        done = u.client('--json', 'ota-reload', new_img, '--wait', 90)
        self.assertEqual(done.returncode, 0, done.stderr + u.text('dev/shm/xz-dev-bridge/reload.log').encode() + u.text('orch-auto.log').encode())
        third_pid = self.running(u, 'third')['pid']
        u.wait(lambda: f'ready {third_pid} v2' in u.text('four-deck.log'), 'v2 four-deck bridge handoff after image reload', 10)
        self.assertNotIn('START_AUTO_BRIDGE_FAILED', u.text('orch-auto.log'))
        self.assertNotIn('another owner exists; startup refused', u.text('orch-auto.log'))
        self.assertNotIn('refused-', u.text('four-deck.log'))
        self.assertIn(f'adopted {third_pid} v2', u.text('four-deck.log'))
        self.assertTrue((four_deck / 'usb-audio').exists() and module.is_dir())
        self.assertEqual(u.text('dev/shm/xz-four-deck/status'), 'READY_CH3_CH4')


# name: (file, text, replacement, tests that must fail)
MUTANTS = {
    'gate: starts without a token': ('dev_bridge_runtime.c', 'if (!xz_dev_token_read(stick, token)) return 0;', '(void)xz_dev_token_read(stick, token);', 'Off.test_no_token'),
    'gate: short tokens count': ('dev_bridge.c', 'n < (ssize_t)XZ_DEV_TOKEN_MIN', 'n < 1', 'Off.test_bad_tokens'),
    'gate: any folder counts as a stick': ('dev_bridge.c', 'if (!xz_dev_stick_valid(stick)) return 0;', 'if (!stick) return 0;', 'unit'),
    'gate: stays open without the file': ('dev_bridge.c', 'return xz_dev_token_read(bridge.stick, now) && xz_dev_token_equal(now, bridge.token);', 'return 1;', 'Off.test_token_removed'),
    'auth: token not compared': ('dev_bridge.c', 'if (!xz_dev_token_equal(header + 24, bridge.token)) {', 'if (0) {', 'Auth.test_every_command'),
    'auth: comparison stops early': ('dev_bridge.c', 'different = (unsigned char)(different | (x[i] ^ y[i]));', 'if (x[i] != y[i]) return 0;', 'unit'),
    'auth: only a prefix compared': ('dev_bridge.c', 'i < XZ_DEV_TOKEN_MAX; i++) different', 'i < 27; i++) different', 'Auth.test_every_command'),
    'auth: guessing is free': ('dev_bridge.c', 'i < bridge.refused && !stopping(); i++) usleep(250000);', 'i < 0; i++) {}', 'Auth.test_guessing_slows_down'),
    'auth: every interface': ('dev_bridge.c', 'setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, interface, sizeof interface) || ', '', 'Auth.test_only_its_interface'),
    'auth: every subnet': ('dev_bridge.c', 'if (on_link(client, &peer) && ', 'if (on_link(client, &peer) >= 0 && ', 'Auth.test_only_its_subnet'),
    'auth: a silent client blocks it': ('dev_bridge.c', '#define HEADER_MS 3000u', '#define HEADER_MS 30000u', 'Auth.test_silent_client'),
    'screen: the hidden page': ('dev_bridge_runtime.c', 'v.xoffset, v.yoffset', 'v.xoffset, 0', 'Commands.test_screen'),
    # Two guards, in submit and in tick: either alone is enough, so both go.
    'hands: a late press': ('xz_bench_control.c', ('if(rc<=0)control.phase=EMPTY;', 'if(stopping()||!now||now>=control.deadline){finish'),
                            ('if(!rc)control.phase=EMPTY;', 'if(stopping()){finish'), 'Commands.test_interface_does_not_answer'),
    'hands: no release': ('dev_bridge.c', 'rc = bridge.env.touch(bridge.env.ctx, 0, 0, 0);', 'rc = 0;', 'Commands.test_tap'),
    'files: any name': ('dev_bridge.c', 'if (!partition_name(partition) || !recording_name(slash + 1)) return -EINVAL;', '', 'Commands.test_file_names'),
    'files: follows links': ('dev_bridge.c', 'int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);\n    if (fd < 0) return refuse(', 'int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);\n    if (fd < 0) return refuse(', 'Commands.test_file_names'),
    'reload: hash not compared': ('dev_bridge.c', '!rc && memcmp(sha, want, sizeof sha)', '0', 'Reload.test_nothing_restarts_on_a_bad_upload'),
    'stems: any name': ('dev_bridge.c', 'if (strspn(file, "0123456789abcdef") != 16 || file[16] != \'/\') return -EINVAL;', 'if (!strchr(file, \'/\')) return -EINVAL;', 'Stems.test_names'),
    'stems: replaces files': ('dev_bridge.c', '} else if (!lstat(path, &st)) { rc = -EEXIST;', '} else if (0) { rc = -EEXIST;', 'Stems.test_never_replaces'),
    'stems: while a deck plays': ('dev_bridge.c', 'else if ((busy = bridge.env.busy ?', 'else if (0 && (busy = bridge.env.busy ?', 'Stems.test_not_while_playing'),
    'stems: follows a folder that is a link': ('dev_bridge.c', 'return lstat(path, &st) || !S_ISDIR(st.st_mode) ? -ENOTDIR : 0;', '(void)st; return 0;', 'Stems.test_links'),
    'reload: staged file not read again': ('dev_bridge.c', 'if (hash_file(path, &bytes, sha) || bytes != s->bytes || memcmp(sha, s->sha, sizeof sha))', 'if ((bytes = 0))', 'Reload.test_nothing_restarts_on_a_bad_upload'),
    'reload: while a deck plays': ('dev_bridge.c', 'if (busy && !(flags & XZ_DEV_OTA_FORCE))', 'if (busy > 99)', 'Reload.test_not_while_playing'),
    'reload: the player\'s output is kept': ('dev_bridge_reload.sh.in', '    st_out=/dev/null\n', '    st_out="$RBP_OUT"\n', 'Reload.test_library'),
    'reload: an older player log stays': ('dev_bridge_reload.sh.in', '    rm -f "$RBP_OUT"\n', '', 'Reload.test_library'),
    'status: no RAM space': ('dev_bridge.c', 'ram_space("/tmp", tmp); ram_space("/dev/shm", shm);', 'ram_space("/none", tmp); ram_space("/none", shm);', 'Commands.test_status'),
    'files: a kept recording is not listed': ('dev_bridge.c', 'if (!strncasecmp(name, "RECOVERED", 9)) return isdigit', 'if (!strncasecmp(name, "RECOVERED", 9)) return 0 && isdigit', 'Commands.test_recovered'),
    'reload: no health check': ('dev_bridge_reload.sh.in', '    healthy "$HEALTH_S" || return 1\n', '', 'Reload.test_library_that_never_answers'),
    'reload: does not wait after the first answer': ('dev_bridge_reload.sh.in', 'sleep "$SETTLE_S"', 'return 0', 'Reload.test_library_that_dies_after_its_first_answer'),
    'reload: image not restored': ('dev_bridge_reload.sh.in', 'cp "$IMAGE.xzdev-prev" "$IMAGE.xzdev-new"', 'true', 'Reload.test_image_whose_player_dies'),
    # What 17ca62f0 did. The unit's posix_spawn answers it with a child that never runs, and 0.
    'reload: every signal in the default set': ('dev_bridge_runtime.c', 'xz_spawn_default_signals(&all);', 'sigfillset(&all); sigdelset(&all, SIGKILL); sigdelset(&all, SIGSTOP);', 'Reload.test_library'),
    'reload: a pid counts as a start': ('dev_bridge.c', 'rc = supervisor_started(why); }', 'rc = 0; (void)supervisor_started; }', 'Reload.test_supervisor_that_never_begins'),
    'reload: a lost status goes unnoticed': ('dev_bridge.c', 'int lost = gone < 0 && errno == ECHILD;', 'int lost = 0;', 'Reload.test_supervisor_that_never_begins_unseen'),
    'reload: a killed supervisor goes unnoticed': ('dev_bridge.c', '(void)reload_running();                  /*', '/*', 'Reload.test_supervisor_killed_before_it_acts'),
    'reload: nothing takes over': ('dev_bridge_reload.sh.in', '( replace "$@" )', 'replace "$@"', 'Reload.test_worker_killed_without_a_player'),
    'reload: the shell talks to nobody': ('dev_bridge_runtime.c', 'addopen(&actions, i, log, O_WRONLY', 'addopen(&actions, i, "/dev/null", O_WRONLY', 'Reload.test_shell_errors_reach_the_log'),
    'reload: hands its ignored signals on': ('dev_bridge_runtime.c', 'POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | ', 'POSIX_SPAWN_SETSIGMASK | ', 'Reload.test_library'),
    'reload: hands its open files on': ('dev_bridge_runtime.c', 'rc = posix_spawn_file_actions_addclose(&actions, (int)number);', 'rc = 0;', 'Reload.test_library'),
    'reload: hands its priority on': ('dev_bridge_runtime.c', '(void)setpriority(PRIO_PROCESS, thread, 0);', '', 'Reload.test_library'),
    'reload: uninitialised signal 65 in sigset_t': ('xz_spawn.h', 'memset(set, 0, sizeof *set);', '(void)set;', 'Reload.test_library'),
    'reload: four-deck bridge left waiting for cable unplug': (
        'dev_bridge_reload.sh.in',
        (': > "$FOUR_DECK/handoff" 2>/dev/null\n    sb_owner',
         ': > "$FOUR_DECK/handoff" 2>/dev/null\n    kill -TERM "$fb_owner"',
         'STOP_PENDING_DISCONNECT*)'),
        ('sb_owner', 'kill -TERM "$fb_owner"', 'NEVER_MATCH*)'),
        'Reload.test_four_deck_bridge_handoff',
    ),
    'reload: new image refuses pre-existing four-deck helper in RAM': (
        '../vendor/tools/xz_runtime/orchestrator.sh',
        ('if [ ! -f "$auto_root/xz-auto-bridge" ] || [ "$(file_md5 "$auto_root/xz-auto-bridge")" != ff09ae2a229793f4b552e57d3e9a87ae ]; then',
         '        mv -f "$auto_root/xz-auto-bridge.next" "$auto_root/xz-auto-bridge" || { rm -f "$auto_root/xz-auto-bridge.next"; return 1; }\n    fi'),
        ('if [ ! -f "$auto_root/xz-auto-bridge" ]; then',
         '        mv -f "$auto_root/xz-auto-bridge.next" "$auto_root/xz-auto-bridge" || { rm -f "$auto_root/xz-auto-bridge.next"; return 1; }\n    else\n        [ "$(file_md5 "$auto_root/xz-auto-bridge")" = ff09ae2a229793f4b552e57d3e9a87ae ] || return 1\n    fi'),
        'Reload.test_four_deck_bridge_handoff',
    ),
    'reload: image loader refuses dead player four-deck owner': (
        '../vendor/tools/xz_runtime/orchestrator.sh',
        'if [ -n "$auto_prev_pid" ] && [ "$auto_prev_pid" != "$auto_pid" ] && rbp_pid_gone "$auto_prev_pid" /proc; then',
        'if false; then',
        'Reload.test_four_deck_bridge_handoff',
    ),
}


def unit_test(kind='plain'):
    binary = build(f'unit-{kind}', *SANITIZERS[kind], mods / 'tests/test_dev_bridge.c',
                   *(mods / s for s in ('dev_bridge.c', 'xz_bench_control.c', 'xz_thread.c', 'sdk/xz_sdk_sha256.c')))
    return subprocess.run([*(['setarch', '-R'] if kind == 'tsan' else []), str(binary)], capture_output=True, text=True, timeout=120)


def run(names):
    loader = unittest.TestLoader()
    suite = loader.loadTestsFromNames(names, sys.modules[__name__])
    return unittest.TextTestRunner(stream=io.StringIO() if mods != MODS else sys.stderr, verbosity=2).run(suite)


def mutate(name):
    global mods
    file, text, replacement, test = MUTANTS[name]
    copy = Path(folder) / f'mutant{list(MUTANTS).index(name)}' / 'mods'
    copy.parent.mkdir()
    for source in {*SOURCES, 'dev_bridge.h', 'dev_bridge_reload.h', 'dev_bridge_reload.sh.in', 'gen_dev_bridge_reload.py', 'tests/test_dev_bridge.c',
                   'tests/test_dev_bridge_player.c', 'tests/test_dev_bridge_rbp.c', *(p.name for p in MODS.glob('*.h'))} | {'sdk/xz_sdk_sha256.h', 'network/ports.h'}:
        (copy / source).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(MODS / source, copy / source)
    vendor = copy.parent / 'vendor/tools/xz_runtime'
    vendor.mkdir(parents=True)
    shutil.copyfile(MODS.parent / 'vendor/tools/xz_runtime/orchestrator.sh', vendor / 'orchestrator.sh')
    source = (copy / file).read_bytes().decode()
    pairs = [(text, replacement)] if isinstance(text, str) else list(zip(text, replacement))
    for text, replacement in pairs:
        if source.count(text) != 1:
            return f'the text to break is there {source.count(text)} times: {text}'
        source = source.replace(text, replacement)
    (copy / file).write_bytes(source.encode())
    subprocess.run([sys.executable, str(copy / 'gen_dev_bridge_reload.py')], check=True)
    mods = copy
    FLAGS.append('-Wno-error')                       # a mutant may leave something unused
    try:
        if test == 'unit':
            library()                                # it must build: a mutant that does not compile proves nothing
            return None if unit_test().returncode else 'the unit test still passes'
        library(), program()
        if name == 'reload: hands its priority on' and subprocess.run(['nice', '-n', '-1', 'true'], capture_output=True).stderr:
            print('NOTE not run here: needs CAP_SYS_NICE')
            return None
        result = run([test])
        if result.skipped:
            print('NOTE not run here: ' + result.skipped[0][1])
            return None
        return None if result.failures or result.errors else f'{test} still passes'
    finally:
        mods = MODS
        FLAGS.pop()


def check_library(path):
    """The player's build has no way to move the bridge: the test switches are not in it, the port's guard is."""
    data = path.read_bytes()
    problems = [f'{word.decode()} is in {path.name}' for word in (b'XZDEV_TEST',) if word in data]
    problems += [f'{word.decode()} is not in {path.name}' for word in (b'VJTOOLS/dev-bridge.token', b'DEV_BRIDGE_LISTENING', b'eth0') if word not in data]
    return problems


def one(item):
    """One piece of the whole, in a process of its own (main): 0 or 1."""
    kind, _, name = item.partition(':')
    if kind == 'unit':
        done = unit_test(name)
        print(done.stdout + done.stderr, end='')
        return done.returncode != 0
    if kind == 'mutant':
        problem = mutate(name)
        print(f'mutant not caught: {problem}' if problem else 'the mutant is caught')
        return problem is not None
    return not run([item]).wasSuccessful()


def main():
    global folder
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--skip-mutants', action='store_true')
    parser.add_argument('--library', type=Path, help='also look into this built ARM runtime')
    parser.add_argument('--jobs', type=int, default=min(8, os.cpu_count() or 1), help='pieces at the same time; most of each is waiting')
    parser.add_argument('--one', help=argparse.SUPPRESS)
    parser.add_argument('--folder', help=argparse.SUPPRESS)
    parser.add_argument('tests', nargs='*', help='only what contains one of these, e.g. Reload, test_tap, unit or mutant')
    args = parser.parse_args()
    if not sys.platform.startswith('linux'):
        print('SKIPPED: needs Linux')
        return 77
    if args.one:
        folder = args.folder
        return int(one(args.one))
    failed = []
    items = [f'unit:{kind}' for kind in SANITIZERS]
    for case in (Off, Auth, Commands, Ears, Stems, Reload):
        items += [f'{case.__name__}.{name}' for name in unittest.TestLoader().getTestCaseNames(case)]
    if not args.skip_mutants:
        items += [f'mutant:{name}' for name in MUTANTS]
    items = [i for i in items if not args.tests or any(t in i for t in args.tests)]
    if subprocess.run([sys.executable, str(MODS / 'gen_dev_bridge_reload.py'), '--check']).returncode:
        failed.append('dev_bridge_reload.h')
    if args.library:
        failed += check_library(args.library)
    with tempfile.TemporaryDirectory(prefix='xzdev-') as folder, concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        list(pool.map(lambda make: make(), (library, program)))

        def piece(item):
            began = time.monotonic()
            done = subprocess.run([sys.executable, __file__, '--one', item, '--folder', folder], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            return item, done.returncode, done.stdout, time.monotonic() - began
        for item, code, output, seconds in pool.map(piece, items):
            print(f'{"FAIL" if code else "ok  "} {seconds:5.1f}s  {item}', flush=True)
            if code or 'skipped' in output or 'NOTE' in output:
                print(output, end='', flush=True)
            if code:
                failed.append(item)
    print('FAIL ' + '; '.join(failed) if failed else f'PASS developer bridge: {len(items)} pieces')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
