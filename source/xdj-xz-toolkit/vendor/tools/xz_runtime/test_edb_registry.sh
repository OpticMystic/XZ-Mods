#!/bin/sh
# Host test for orchestrator.sh's EDB_REGISTRY block (GitHub #6: other players freeze browsing the XZ's USB
# after the loader restarts the player, because the stock registry on TCP 12523 still points at the dead
# player's database port).
# Linux: wsl -d Ubuntu -u root --exec sh test_edb_registry.sh   (needs python3; tries dash, bash, busybox sh)
# Real processes stand in for the registry daemon and the player; a fixture /proc checks the parsing against
# the unit's /proc/net/tcp format. The port is an unused high port, not 12523, so nothing else on the host is hit.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
LOADER=${XZ_LOADER:-$HERE/orchestrator.sh}  # XZ_LOADER=<released bootstrap.sh> shows the failure without the fix
WORK=$(mktemp -d "${TMPDIR:-/tmp}/xz-edb-registry-test.XXXXXX" 2>/dev/null || mktemp -d /root/xz-edb-registry-test.XXXXXX) || exit 1
FAILED=0
PIDS=""
cleanup() { for p in $PIDS; do kill -KILL "$p" 2>/dev/null; done; rm -rf "$WORK"; }
trap cleanup 0

sed -n '/^# EDB_REGISTRY_BEGIN$/,/^# EDB_REGISTRY_END$/p' "$LOADER" > "$WORK/block.sh"
[ "$(wc -l < "$WORK/block.sh")" -gt 20 ] || { echo "FAIL: EDB_REGISTRY block not found"; exit 1; }
grep -q '^    stop_stale_edb_registry$' "$LOADER" || { echo "FAIL: launch_runtime_rbp does not call it"; exit 1; }
# Every path that starts a player goes through launch_runtime_rbp, and the call comes before the launch.
awk '/^launch_runtime_rbp\(\) \{/{f=1} f&&/stop_stale_edb_registry/{s=NR} f&&/\.\/rbp /{if(!s){print "late"}; exit}' \
    "$LOADER" | grep -q late && { echo "FAIL: registry stop comes after the launch"; exit 1; }
# ... and between the two the loader starts a new registry, or the player forks itself to be one.
awk '/^launch_runtime_rbp\(\) \{/{f=1} f&&/^    stop_stale_edb_registry$/{s=NR} f&&/^    start_edb_registry$/{if(s)n=NR}
     f&&/\.\/rbp /{exit !n}' "$LOADER" || { echo "FAIL: launch_runtime_rbp starts no registry before the player"; exit 1; }
grep -q '^export EDB_BIN="/usr/bin"$' "$LOADER" || { echo "FAIL: EDB_BIN is not exported as apl_start does"; exit 1; }

PORT=$(python3 -c 'import socket;s=socket.socket();s.bind(("0.0.0.0",0));print(s.getsockname()[1])')
OTHER=$(python3 -c 'import socket;s=socket.socket();s.bind(("0.0.0.0",0));print(s.getsockname()[1])')

listener() { # port [ignore-term] -> pid on stdout once listening
    # stdout/stderr away from the caller's $(...), or the substitution waits for the listener to exit
    python3 - "$1" "${2:-}" "$WORK/ready.$1" >/dev/null 2>&1 <<'EOF' &
import signal, socket, sys, time, os
if sys.argv[2]:
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("0.0.0.0", int(sys.argv[1]))); s.listen(4)
open(sys.argv[3], "w").close()
while True:
    time.sleep(1)
EOF
    lp=$!
    i=0; while [ ! -f "$WORK/ready.$1" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
    rm -f "$WORK/ready.$1"
    PIDS="$PIDS $lp"
    echo "$lp"
}
alive() { kill -0 "$1" 2>/dev/null && [ "$(awk '{print $3}' "/proc/$1/stat" 2>/dev/null)" != Z ]; }
check() { # name condition message
    if eval "$2"; then echo "ok   $1: $3"; else echo "FAIL $1: $3"; FAILED=1; fi
}
run() { # shell command (may be two words: "busybox sh"), function call -> output of the block run in that shell
    $1 -c ". '$WORK/block.sh'; log() { echo \"LOG \$*\"; }; $2" 2>&1
}

pidof rbp >/dev/null 2>&1 && { echo "FAIL: a process named rbp already runs on this host"; exit 1; }

# Fixture /proc in the unit's format: the registry listens on 0.0.0.0:30EB (inode 4242), a CDJ connection to it
# is established (inode 4243, must not count), the player's database server listens on another port (4244).
FIX="$WORK/proc"
mkdir -p "$FIX/net" "$FIX/101/fd" "$FIX/202/fd" "$FIX/303/fd"
cat > "$FIX/net/tcp" <<'EOF'
  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode
   0: 00000000:30EB 00000000:0000 0A 00000000:00000000 00:00000000 00000000     0        0 4242 1 c3b8c000 100 0 0 10 0
   1: 3BA8FEA9:30EB 034DFEA9:9C40 01 00000000:00000000 00:00000000 00000000     0        0 4243 1 c3b8c400 20 4 30 10 -1
   2: 00000000:E540 00000000:0000 0A 00000000:00000000 00:00000000 00000000     0        0 4244 1 c3b8c800 100 0 0 10 0
EOF
ln -s 'socket:[4242]' "$FIX/101/fd/7"; ln -s '/dev/null' "$FIX/101/fd/0"
ln -s 'socket:[4243]' "$FIX/202/fd/9"
ln -s 'socket:[4244]' "$FIX/303/fd/11"

# Stands in for /usr/bin/edb_streamd, which exits when the port is taken (run under qemu-arm: "Address already in use").
mkdir "$WORK/edb"
cat > "$WORK/edb/edb_streamd" <<EOF
#!$(command -v python3)
import socket, time
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("0.0.0.0", $PORT)); s.listen(4)
open("$WORK/ready.$PORT", "w").close()
while True:
    time.sleep(1)
EOF
chmod 755 "$WORK/edb/edb_streamd"

SHELLS=""
for s in dash bash "busybox sh"; do
    set -- $s
    command -v "$1" >/dev/null 2>&1 && SHELLS="$SHELLS|$s"
done
# The unit's own busybox version (1.20.2) with its applets first in PATH, when built
# (tools: bb120_build.sh / bb120_applets.sh in the network stream folder): its pidof lists zombies and its grep -x
# behaves differently from 1.36, which is how both defects of the first version slipped through.
if [ -n "${XZ_BUSYBOX_120_DIR:-}" ] && [ -x "$XZ_BUSYBOX_120_DIR/sh" ]; then
    SHELLS="$SHELLS|env PATH=$XZ_BUSYBOX_120_DIR:/usr/sbin:/usr/bin:/sbin:/bin $XZ_BUSYBOX_120_DIR/sh"
fi
IFS_SAVE=$IFS
IFS='|'
for sh_cmd in ${SHELLS#|}; do
    IFS=$IFS_SAVE
    name=$sh_cmd; case "$sh_cmd" in env*) name=busybox-1.20;; esac
    sh_bin() { $sh_cmd "$@"; }
    # 1. parsing: only the listening socket on the port, in the unit's /proc/net/tcp format
    got=$(run "$sh_cmd" "edb_registry_pids '$FIX' 12523" | tr '\n' ' ')
    check "$name/parse" '[ "$got" = "101 " ]' "fixture: registry PID 101 only (got '$got')"
    got=$(run "$sh_cmd" "edb_registry_pids '$FIX' 58688" | tr '\n' ' ')
    check "$name/parse-other" '[ "$got" = "303 " ]' "fixture: port 58688 (E540) maps to PID 303 (got '$got')"

    # 2. stale registry, no player: it is stopped, the other listener is not
    reg=$(listener "$PORT"); oth=$(listener "$OTHER")
    out=$(run "$sh_cmd" "stop_stale_edb_registry /proc $PORT")
    sleep 0.3
    check "$name/stale" '! alive "$reg"' "stale registry stopped"
    check "$name/stale-log" 'echo "$out" | grep -q "EDB_REGISTRY: stopped the registry the previous player left (PID(s) $reg, TCP $PORT)"' "log names PID and port"
    check "$name/others" 'alive "$oth"' "a listener on another port is left alone"
    kill -KILL "$oth" 2>/dev/null

    # 3. a registry that ignores SIGTERM is killed within the wait
    reg=$(listener "$PORT" ignore-term)
    t0=$(date +%s)
    run "$sh_cmd" "stop_stale_edb_registry /proc $PORT" >/dev/null
    t1=$(date +%s)
    sleep 0.3
    check "$name/term-ignored" '! alive "$reg"' "SIGTERM-proof registry killed"
    check "$name/term-wait" '[ $((t1 - t0)) -le 5 ]' "within 5 s ($((t1 - t0)) s)"

    # 4. a running player keeps its registry (the loader must never cut a live player off the link)
    reg=$(listener "$PORT")
    cp "$(command -v sleep)" "$WORK/rbp"
    "$WORK/rbp" 30 &
    player=$!; PIDS="$PIDS $player"
    sleep 0.2
    out=$(run "$sh_cmd" "XZ_EDB_PLAYER_WAIT=2 stop_stale_edb_registry /proc $PORT")
    check "$name/player-alive" 'alive "$reg"' "registry of a running player left alone"
    check "$name/player-log" 'echo "$out" | grep -q "a player is running"' "and logged"
    kill -KILL "$player" "$reg" 2>/dev/null
    wait "$player" 2>/dev/null

    # 4b. the killed player is still going away when the stop runs (seen on the unit: listed 1 s after the kill):
    #     the stop waits for it and then stops the registry
    reg=$(listener "$PORT")
    "$WORK/rbp" 2 &
    player=$!; PIDS="$PIDS $player"
    sleep 0.2
    out=$(run "$sh_cmd" "stop_stale_edb_registry /proc $PORT")
    sleep 0.3
    check "$name/player-going" '! alive "$reg"' "player gone within the wait: registry stopped"
    check "$name/player-going-log" 'echo "$out" | grep -q "stopped the registry"' "and logged"
    wait "$player" 2>/dev/null

    # 5. nothing left behind
    out=$(run "$sh_cmd" "stop_stale_edb_registry /proc $PORT")
    check "$name/none" 'echo "$out" | grep -q "no registry left behind"' "no registry: logged, nothing killed"

    # 6. the dead player's registry is replaced by a new daemon, on core 0, holding nothing of the caller's
    reg=$(listener "$PORT")
    rm -f "$WORK/ready.$PORT"
    out=$(run "$sh_cmd" "EDB_BIN='$WORK/edb'; stop_stale_edb_registry /proc $PORT; start_edb_registry")
    new=$(echo "$out" | sed -n 's/.*started .*edb_streamd (PID \([0-9]*\)).*/\1/p')
    PIDS="$PIDS $new"
    i=0; while [ ! -f "$WORK/ready.$PORT" ] && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
    rm -f "$WORK/ready.$PORT" # or the next shell's first listener() returns before it listens
    got=$(run "$sh_cmd" "edb_registry_pids /proc $PORT" | tr '\n' ' ')
    check "$name/start" '! alive "$reg" && [ -n "$new" ] && [ "$got" = "$new " ]' "a new daemon holds the port (PID $new, port held by '$got')"
    check "$name/start-core" 'grep -q "^Cpus_allowed_list:[[:space:]]*0$" "/proc/$new/status"' "on core 0"
    check "$name/start-fds" '[ "$(for fd in 0 1 2; do readlink "/proc/$new/fd/$fd"; done | sort -u)" = /dev/null ]' "no descriptor of the udev chain"
    # 7. a registry that stayed keeps the port: the second daemon goes by itself
    out=$(run "$sh_cmd" "EDB_BIN='$WORK/edb'; start_edb_registry")
    second=$(echo "$out" | sed -n 's/.*(PID \([0-9]*\)).*/\1/p')
    i=0; while alive "$second" && [ "$i" -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
    check "$name/start-twice" 'alive "$new" && ! alive "$second"' "one daemon, the first"
    kill -KILL "$new" 2>/dev/null
    # 8. no daemon on the unit: the player is started all the same
    out=$(run "$sh_cmd" "EDB_BIN='$WORK/none'; start_edb_registry && echo went-on")
    check "$name/start-missing" 'echo "$out" | grep -q "is missing" && echo "$out" | grep -q went-on' "logged, not fatal"
    IFS='|'
done
IFS=$IFS_SAVE
[ -n "$SHELLS" ] || { echo "FAIL: no shell found"; exit 1; }
[ "$FAILED" = 0 ] && echo "PASS test_edb_registry" || echo "FAIL test_edb_registry"
exit "$FAILED"
