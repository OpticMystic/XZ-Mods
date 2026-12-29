#!/usr/bin/env python3
"""Unit tests for tools/xz_hil_suite.py over a stand-in XZDV/XZDR TCP server."""
from __future__ import annotations

import hashlib
import io
import json
import math
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading
import unittest
import wave

sys.path.insert(0, str(Path(__file__).resolve().parent))
import xz_hil_suite as hil  # noqa: E402
import xz_hw_test as hw     # noqa: E402

TOKEN = 'hil-test-token-1234567890'


def make_clean_wav(seconds: float = 3.2, freq: float = 220.0) -> bytes:
    buf = io.BytesIO()
    nframes = int(hw.RATE * seconds)
    samples = bytearray()
    for i in range(nframes):
        v = int(10000 * math.sin(2.0 * math.pi * freq * i / hw.RATE))
        samples += struct.pack('<hh', v, v)
    with wave.open(buf, 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(hw.RATE)
        w.writeframes(bytes(samples))
    return buf.getvalue()


class FakeXZServer:
    """Implements the binary XZDV/XZDR v1 Developer Bridge protocol for all 6 HIL checks."""

    def __init__(self, wedge_sfs: bool = False, bad_wav: bool = False):
        self.wedge_sfs = wedge_sfs
        self.bad_wav = bad_wav
        self.pid = 1412
        self.reload_id = 0
        self.last_reload = None
        self.load_lock = 0
        self.interface_modern = 0
        self.screen_id = 0  # 0=PLAY, 1=BROWSE
        self.tracks = [101, 102, 103, 104]
        self.decks = {
            0: {'id': 0, 'playing': 0, 'elapsed': 1000, 'load_state': 4, 'sub_state': 0},
            1: {'id': 0, 'playing': 0, 'elapsed': 1000, 'load_state': 4, 'sub_state': 0},
            2: {'rev': 1, 'loaded': 0, 'playing': 0, 'elapsed': 1000},
            3: {'rev': 1, 'loaded': 0, 'playing': 0, 'elapsed': 1000},
        }
        self.route_up = 1
        self.track_next_held = False
        self.sfs_loads = 0
        self.rec_active = 0
        self.rec_gen = 1
        self.arm_token = 77
        self.recordings = {}
        self.uploads = {}

        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(('127.0.0.1', 0))
        self.sock.listen(4)
        self.port = self.sock.getsockname()[1]
        self._stop = False
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()

    def close(self):
        self._stop = True
        self.sock.close()
        self._thread.join(timeout=2.0)

    def _tick_decks(self):
        for d in range(4):
            if self.decks[d]['playing']:
                self.decks[d]['elapsed'] += 180

    def _exact(self, conn: socket.socket, n: int) -> bytes:
        out = bytearray()
        while len(out) < n:
            part = conn.recv(n - len(out))
            if not part:
                raise EOFError
            out += part
        return bytes(out)

    def _reply(self, conn: socket.socket, cmd: int, req_id: int, status: int, payload: bytes = b''):
        hdr = struct.pack('<4sHHIiQ', b'XZDR', hw.VERSION, cmd, req_id, status, len(payload))
        tail = hashlib.sha256(payload).digest() if payload else b''
        conn.sendall(hdr + payload + tail)

    def _serve(self):
        while not self._stop:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                return
            with conn:
                while not self._stop:
                    try:
                        hdr = self._exact(conn, 152)
                    except (EOFError, OSError):
                        break
                    magic, ver, cmd, req_id, _flags, length = struct.unpack('<4sHHIIQ', hdr[:24])
                    tok = hdr[24:152].rstrip(b'\0').decode('ascii', 'replace')
                    payload = self._exact(conn, length) if length else b''
                    if magic != b'XZDV' or ver != hw.VERSION:
                        break
                    if tok != TOKEN:
                        self._reply(conn, cmd, req_id, -13, b'')
                        break
                    self._tick_decks()
                    status, body = self._handle(cmd, payload)
                    self._reply(conn, cmd, req_id, status, body)

    def _handle(self, cmd: int, payload: bytes) -> tuple[int, bytes]:
        if cmd == hw.STATUS:
            return 0, json.dumps({
                'pid': self.pid,
                'interface_answers': True,
                'reload_running': False,
                'reload': self.last_reload,
            }).encode()
        if cmd == hw.SCREEN:
            # Multi-color gradient RGB565 800x480
            row = struct.pack('<' + 'H' * hw.WIDTH, *((x * 37) & 0xffff for x in range(hw.WIDTH)))
            return 0, row * hw.HEIGHT
        if cmd == hw.FILES:
            recs = [{'name': k, 'bytes': len(v), 'modified': idx} for idx, (k, v) in enumerate(self.recordings.items())]
            return 0, json.dumps({'recordings': recs}).encode()
        if cmd == hw.GET:
            name = payload.decode('ascii')
            if name == 'session':
                return 0, b'XZ_MODS_SESSION_OK\n'
            if name in self.recordings:
                return 0, self.recordings[name]
            return -2, b'not found'
        if cmd == hw.OTA_PUT:
            kind, _zero = struct.unpack_from('<II', payload, 0)
            sha = payload[8:40]
            self.uploads[(kind, sha)] = payload[40:]
            return 0, b''
        if cmd == hw.OTA_APPLY:
            kind, _flags = struct.unpack_from('<II', payload, 0)
            sha = payload[8:40]
            if (kind, sha) not in self.uploads:
                return -2, b'missing upload'
            self.reload_id += 1
            self.pid += 101
            self.last_reload = {'id': self.reload_id, 'state': 'ok', 'detail': 'reloaded in test'}
            return 0, json.dumps({'reload': self.reload_id}).encode()
        if cmd == hw.OP:
            op_num, deck, a0, a1, a2, a3 = struct.unpack('<II4i', payload)
            return 0, struct.pack('<5i', *self._op(op_num, deck, a0, a1, a2, a3))
        return -95, b'unsupported'

    def _op(self, op_num: int, d: int, a0: int, a1: int, a2: int, a3: int) -> tuple[int, int, int, int, int]:
        if op_num == 20 and d == 4:
            return 0, 0x1ff, 0, 0, 0
        if op_num == 13 and d == 4:
            if a0 == 4:
                self.interface_modern = a1
            return 0, self.interface_modern, 1, 0, 0
        if op_num == 21 and d == 4:
            if a0 == 1:
                self.screen_id = 1
            return 0, 2, 0, 0, 0
        if op_num == 31 and d == 4 and a0 >= 0:
            tid = self.tracks[a0] if a0 < len(self.tracks) else 0
            return 0, len(self.tracks), tid, 0, self.screen_id
        if op_num == 31 and d < 2 and a0 == 0:
            return 0, 0, 1, (self.sfs_loads << 16) | 1, 1
        if op_num == 22 and d == 4 and a0 == 0:
            if a1 != -1:
                self.load_lock = a1
            return 0, 1, self.load_lock, 5, 3
        if op_num == 9:
            if d < 2:
                dk = self.decks[d]
                return 0, dk['id'], 1 if dk['playing'] else 0, 2, dk['elapsed']
            if d in (2, 3):
                dk = self.decks[d]
                return 0, dk['rev'], dk['loaded'], self.route_up, dk['elapsed']
            return 0, 0, 2, 1, 1
        if op_num == 2:
            if d < 2:
                if self.load_lock and self.decks[d]['playing']:
                    return -16, 0, 0, 0, 0
                self.decks[d]['id'] = a0
                return 0, a0, 0, 0, 0
            self.decks[d]['rev'] += 1
            self.decks[d]['loaded'] = 1
            return 0, self.decks[d]['rev'], 1, 0, 0
        if op_num == 1:
            self.decks[d]['playing'] = a1
            return 0, 0, 0, 0, 0
        if op_num == 3:
            self.decks[d]['elapsed'] = a1
            return 0, 0, 0, 0, 0
        if op_num == 29 and d < 2:
            dk = self.decks[d]
            packed = (dk['load_state'] & 0xff) | ((dk['sub_state'] & 0xff) << 8)
            return 0, 1, len(self.tracks), dk['playing'], packed
        if op_num == hw.OP_RAW_KEY:
            if d == 4:
                code, how, ch = a0, a1, a2
                if code == hw.DECK_KEYS['LOAD'] and ch == 1:
                    if not (self.load_lock and self.decks[0]['playing']):
                        self.decks[0]['id'] = self.tracks[1]
                elif code == hw.DECK_KEYS['TRACK_NEXT'] and ch == 1:
                    self.track_next_held = (how == hw.PRESS)
                elif code == hw.GLOBAL_KEYS['BACK'] and how == hw.HOLD_KEY:
                    self.screen_id = 0
                return 0, 1, 0, 0, 0
            # OP_JOG on deck 0/1
            if d == 0 and self.track_next_held:
                if self.wedge_sfs:
                    self.decks[0]['load_state'] = 7
                    self.decks[0]['sub_state'] = 14
                else:
                    self.sfs_loads += 1
                    cur = self.decks[0]['id']
                    nxt = next(t for t in self.tracks if t != cur)
                    self.decks[0]['id'] = nxt
                    self.decks[0]['load_state'] = 4
                    self.decks[0]['sub_state'] = 0
            return 0, 1, 0, 0, 0
        if op_num == 19 and d == 4:
            self.arm_token += 1
            flags = 1 | (2 if self.rec_active else 0) | (4 if a0 == 1 else 0)
            return 0, flags, 3500 if self.rec_active else 0, self.rec_gen, self.arm_token
        if op_num == 18 and d == 4:
            if a3 != hil.REC_MAGIC or a0 != 1:
                return -22, 0, 0, 0, 0
            if a2 == 0 and not self.rec_active:
                self.rec_active = 1
                self.rec_gen += 1
            elif a2 == 1 and self.rec_active:
                self.rec_active = 0
                wav = b'RIFF' + b'\0' * 100 if self.bad_wav else make_clean_wav(3.2)
                if self.bad_wav:
                    # Silent valid WAV triggers DSP failure
                    buf = io.BytesIO()
                    with wave.open(buf, 'wb') as w:
                        w.setnchannels(2)
                        w.setsampwidth(2)
                        w.setframerate(hw.RATE)
                        w.writeframes(b'\x00\x00\x00\x00' * hw.RATE)
                    wav = buf.getvalue()
                self.recordings[f'rec:usb1/sda1/REC{self.rec_gen:03d}.WAV'] = wav
            return 0, self.rec_gen, self.rec_active, 0, 0
        return -22, 0, 0, 0, 0


class HilSuiteTests(unittest.TestCase):
    def test_full_suite_pass_with_ota(self):
        srv = FakeXZServer()
        try:
            with tempfile.TemporaryDirectory() as td:
                td_path = Path(td)
                tok_file = td_path / 'token'
                tok_file.write_text(TOKEN + '\n', encoding='ascii')
                ota_so = td_path / 'libxz-mods-development.so'
                # Minimal valid ARM32 ET_DYN ELF header (e_type=3, e_machine=40)
                elf_hdr = b'\x7fELF\x01\x01\x01' + b'\x00' * 9 + struct.pack('<HH', 3, 40) + b'\x00' * 64
                ota_so.write_bytes(elf_hdr)
                out_dir = td_path / 'artifacts'

                code = hil.main([
                    '--host', '127.0.0.1',
                    '--port', str(srv.port),
                    '--token-file', str(tok_file),
                    '--ota-file', str(ota_so),
                    '--force',
                    '--rec-seconds', '0.1',
                    '--out-dir', str(out_dir),
                ])
                self.assertEqual(code, 0)
                self.assertTrue((out_dir / 'hil-screen.png').is_file())
                self.assertTrue(any(out_dir.glob('REC*.WAV')))
        finally:
            srv.close()

    def test_sfs_wedge_and_silent_rec_fail_cleanly(self):
        srv = FakeXZServer(wedge_sfs=True, bad_wav=True)
        try:
            with tempfile.TemporaryDirectory() as td:
                td_path = Path(td)
                tok_file = td_path / 'token'
                tok_file.write_text(TOKEN + '\n', encoding='ascii')
                out_dir = td_path / 'artifacts'
                with hw.Bridge('127.0.0.1', TOKEN, srv.port) as bridge:
                    args = hil.build_parser().parse_args([
                        '--host', '127.0.0.1',
                        '--port', str(srv.port),
                        '--token-file', str(tok_file),
                        '--skip-ota',
                        '--only', 'sfs-load-lock,master-rec-dsp',
                        '--rec-seconds', '0.1',
                        '--out-dir', str(out_dir),
                    ])
                    # Fast fail timeout check on master-rec-dsp + sfs-load-lock
                    code, report = hil.run_suite(bridge, args)
                self.assertEqual(code, 1)
                statuses = {c['id']: c['status'] for c in report['checks']}
                self.assertEqual(statuses['sfs-load-lock'], 'FAIL')
                self.assertEqual(statuses['master-rec-dsp'], 'FAIL')
                self.assertEqual(statuses['ota-reload'], 'SKIP')
        finally:
            srv.close()


if __name__ == '__main__':
    unittest.main()
