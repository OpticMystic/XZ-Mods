# Foreground USB App Jog-Wheel LCD IPC (`xz_jog_ipc`)

Foreground USB applications (`kind = XZ_SDK_APPLICATION`) can drive the physical
left/right jog-wheel LCDs over a privileged `AF_UNIX` stream socket while active.

## Environment & Authorization

- When the SDK host spawns a foreground `XZ_SDK_APPLICATION`, it removes any
  inherited `XZ_JOG_IPC_SOCKET` and sets:
  `XZ_JOG_IPC_SOCKET=/tmp/xz-mods-jog.sock` (socket file permissions `0600`).
- Extensions (`XZ_SDK_EXTENSION`) and background processes do not receive the
  variable and are rejected on connect.
- On every connection, the server checks `SO_PEERCRED` (`getsockopt`). Only a
  peer whose PID matches the active foreground application PID (or an isolated
  process group created by `POSIX_SPAWN_SETPGROUP`) is accepted; unauthorized
  peers are closed immediately.

## Wire Protocol

Each message starts with a fixed 24-byte host-endian `struct xz_jog_ipc_header`
followed by `payload_len` bytes (`<= 2048`):

| Field | Size | Value |
| --- | --- | --- |
| `magic` | `uint32_t` | `0x474f4a58` (`XZ_JOG_IPC_MAGIC`) |
| `version` | `uint32_t` | `1` (`XZ_JOG_IPC_VERSION`) |
| `cmd` | `uint32_t` | `1..5` (see below) |
| `side` | `uint32_t` | `1` (left), `2` (right), or `0` (both, `CLEAR`/`RELEASE` only) |
| `seq` | `uint32_t` | caller sequence counter |
| `payload_len` | `uint32_t` | exact payload byte length |

### Commands

1. `XZ_JOG_IPC_SET_INFO (1)` — 36-byte `struct xz_jog_ipc_info` (`position_ms`,
   `length_ms < 128 min`, `position_ms <= length_ms`, `bpm_x100`, `track_bpm_x100`,
   `tempo_rate`, `tempo_range in {0,6,10,16,100}`, `key_code`, `sync_mode <= 2`,
   boolean flags, `reserved[2]`).
2. `XZ_JOG_IPC_SET_WAVE (2)` — 1804-byte `struct xz_jog_ipc_wave`:
   4-byte `header_flag` followed by `1800` bytes (300 x 6-byte RGB/height cells),
   encoded with `xz_jd_wave_encode_rgb`.
3. `XZ_JOG_IPC_SET_ARTWORK_PACKET (3)` — 64-byte raw `0x33` jog artwork packet
   (`payload[1] == 0x33`). Packets are queued in a bounded 64-entry FIFO per side
   and stamped with the physical side nibble before transmission.
4. `XZ_JOG_IPC_CLEAR (4)` — `payload_len == 0`. Clears app info/wave/artwork on
   `side` (`0` clears both sides).
5. `XZ_JOG_IPC_RELEASE (5)` — `payload_len == 0`. Releases app ownership on
   `side` (`0` releases both sides) so stock jog display resumes immediately.

## Automatic Restoration & `MODS OFF`

- Calling `RELEASE`, exiting/stopping the foreground app, or activating `MODS OFF`
  yields jog LCD ownership immediately without interrupting audio.
- `jog_display` transitions cleanly back through `XZ_JD_NATIVE_CLEAR ->
  XZ_JD_REPLAY -> XZ_JD_NATIVE` so captured native deck packets (or routed Deck
  3/4 packets) reappear automatically.
- The real-time `JogCpuCom::assemble` hook uses `atomic_load` fast paths and
  `pthread_mutex_trylock` only when an override is active, never blocking on
  normal frames.
