#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# XDJ-XZ volatile loader and hardware diagnostic probe (firmware 1.26).

export PATH="/usr/sbin:/usr/bin:/sbin:/bin:/root/pdj:$PATH"

# LOADER_RAM_BEGIN
# Run from a RAM copy, started in /. The stock decryptor loop-mounts autoexec.bin at /mnt/iso, runs this script
# from there and, once it returns, unmounts /mnt/iso a single time. A shell keeps its script open, and each
# background subshell below (the coldplug watcher, the early-boot verifier) is a fork that kept that descriptor
# and /mnt/iso busy, so the image's loop device stayed for the whole power-on and USB STOP could not unmount the
# stick. Any failure here runs the script from /mnt/iso as before.
# "gen" in the name tells later loaders that what this one leaves running never restarts a player over them
# (legacy_loader_running).
case "$0" in
    /dev/shm/xz-loader-*/autoexec.sh) rm -rf "${0%/autoexec.sh}" 2>/dev/null ;;
    autoexec.sh|*/autoexec.sh)
        XZ_LOADER_RAM="/dev/shm/xz-loader-gen-$$"
        if mkdir "$XZ_LOADER_RAM" 2>/dev/null && cat "$0" > "$XZ_LOADER_RAM/autoexec.sh" 2>/dev/null && cd /; then
            exec /bin/sh "$XZ_LOADER_RAM/autoexec.sh" "$@"
        fi
        rm -rf "$XZ_LOADER_RAM" 2>/dev/null
        ;;
esac
# LOADER_RAM_END

USB="$1"
export XZ_MODS_USB="$USB"
export XZ_MODS_DECK_INPUT_TRACE=1
OUT="$USB/XZ_RUNTIME"
LOG="$OUT/session.txt"
RBP="/root/pdj/rbp"
# As stock apl_start exports it: rbp takes edb_streamd and kill_daemon from here. udev, which runs this loader, has none.
export EDB_BIN="/usr/bin"
RBP_NEXT="/root/pdj/rbp.xzmod"
RBP_REAL="/root/pdj/rbp.elf"
RBP_WRAP_NEXT="/root/pdj/rbp.wrap.next"
RBP_WRAP_FIRED="/dev/shm/xz-rbp-wrap-fired"
PAYLOAD_ROOT="/dev/shm/xz-boot-payload-$$"
SOURCE_RBP="$PAYLOAD_ROOT/rbp.patched"
EXPECTED_MD5_FILE="$PAYLOAD_ROOT/rbp.patched.md5"
SOURCE_GUI="$PAYLOAD_ROOT/gui/imagedata.dat"
EXPECTED_GUI_MD5_FILE="$PAYLOAD_ROOT/gui/imagedata.dat.md5"
GUI_RAM="/dev/shm/xz_imagedata.dat"
GUI_STAGE="$GUI_RAM.next"
GUI_BRAND_STAMP="/dev/shm/xz_imagedata.branding.md5"
GUI_TARGET="/root/gui/pset/imagedata/imagedata.dat"
SOURCE_FB_TOOL="$PAYLOAD_ROOT/tools/xz-fb-overlay"
FB_TOOL_RAM="/dev/shm/xz-fb-overlay"
SOURCE_HOOK="$PAYLOAD_ROOT/tools/libxz-directfb-hook.so"
EXPECTED_HOOK_MD5_FILE="$PAYLOAD_ROOT/tools/libxz-directfb-hook.so.md5"
HOOK_RAM="/dev/shm/libxz-directfb-hook.so"
SOURCE_MODS="$PAYLOAD_ROOT/tools/libxz-mods.so"
MODS_RAM="/dev/shm/libxz-mods.so"
MODS_MODE=""
SOURCE_GUI_IP_PATCH="$PAYLOAD_ROOT/tools/xz-gui-ip-patch"
EXPECTED_GUI_IP_PATCH_MD5_FILE="$PAYLOAD_ROOT/tools/xz-gui-ip-patch.md5"
GUI_IP_PATCH_RAM="/dev/shm/xz-gui-ip-patch"
NETWORK_TOOLS_RAM="/dev/shm"
DJLINK_RAM="/dev/shm/xz-djlink"
LINK_RAM="/dev/shm/xz-link"
LIVESTEMS_RAM="/dev/shm/xz-livestems"
APPLYING_FLAG="/tmp/xz_mod_applying"
APPLIED_FLAG="/tmp/xz_mod_applied"
APPLIED_RUNTIME_STAMP="/dev/shm/xz-applied-runtime"
EARLY_BOOT_GEN_FILE="/dev/shm/xz-early-boot-gen"
LOADER_LOCK="/tmp/xz_mod_loader_lock"
PAYLOAD_LOOP=""
PAYLOAD_MOUNTED=0
LOADER_LOCK_OWNED=0
STAGE_STATE=""
RBP_OPTIONS_COLLECTED=0
RBP_VERIFIED_INODE=""
RBP_VERIFIED_MD5=""
RBP_WRAPPER_INSTALLED=0
PAYLOAD_HANDED_OFF=0
BG_PIDS=""
STOCK_STOPPED=0
STOCK_EDB_PID=""

mkdir -p "$OUT" 2>/dev/null

# Probe sub-second sleep once (BusyBox 1.20 may have usleep, float sleep, or integer sleep only).
SHORT_SLEEP_MODE="int"
if usleep 10000 2>/dev/null; then
    SHORT_SLEEP_MODE="usleep"
elif sleep 0.01 2>/dev/null; then
    SHORT_SLEEP_MODE="float"
fi

nap_200ms() {
    case "$SHORT_SLEEP_MODE" in
        usleep) usleep 200000 ;;
        float)  sleep 0.2 ;;
        *)      sleep 1 ;;
    esac
}

ticks_for_seconds() {
    if [ "$SHORT_SLEEP_MODE" = int ]; then
        echo "$1"
    else
        echo $(($1 * 5))
    fi
}

log() {
    echo "[$(date '+%Y-%m-%d %H:%M:%S')] $1" >> "$LOG" 2>/dev/null
}

log_command() {
    title="$1"
    shift
    log "--- $title ---"
    "$@" >> "$LOG" 2>&1 || log "$title unavailable or failed (status $?)."
}

network_snapshot() {
    log_command "ifconfig -a" ifconfig -a
    log_command "route -n" route -n
    log_command "netstat listeners" netstat -lnt
    if [ -r /proc/net/arp ]; then
        log "--- /proc/net/arp ---"
        cat /proc/net/arp >> "$LOG" 2>&1
    fi
}

configure_vj_network() {
    # The address belongs to the stock player, as on a stock unit: on each Ethernet connect rbp runs udhcpc once
    # (Autoip::run -> get_dhcp) and, without a lease, picks 169.254.<MAC[4]>.<MAC[5]> with ARP conflict probing
    # (get_ipaddr, autoip_set_addr_next); its Pro DJ Link and NFS export follow eth0's address. The loader used to
    # give an address-less eth0 a fixed 169.254.168.59/16 here: every modded unit got the same address, and
    # rbp's get_dhcp took any non-zero address for a lease, so the unit never asked the router (link stuck on
    # 169.254 while computers on the router's subnet could not reach it). Only observe now.
    CURRENT_IP=$(ifconfig eth0 2>/dev/null | sed -n 's/.*inet addr:\([0-9.]*\).*/\1/p' | head -n 1)
    if [ -n "$CURRENT_IP" ]; then
        echo "$CURRENT_IP" > /tmp/xz_vj_ip
        log "VJ_NETWORK_READY: interface=eth0 address=$CURRENT_IP receiver=tcp46705 source=stock"
    else
        log "VJ_NETWORK_READY: interface=eth0 address=none-yet receiver=tcp46705 source=stock (the player assigns it)"
    fi
}

usb_gadget_snapshot() {
    log "--- USB gadget/UDC read-only inventory ---"
    log_command "kernel" uname -a
    log_command "loaded USB modules" sh -c "lsmod | grep -Ei 'usb|gadget|udc|arcotg|pmulti|function'"
    log_command "UDC sysfs" sh -c "for u in /sys/class/udc/*; do [ -e \"\$u\" ] || continue; echo UDC=\$u; for f in state current_speed maximum_speed is_otg function; do [ -r \"\$u/\$f\" ] && echo \"\$f=\$(cat \"\$u/\$f\")\"; done; [ -r \"\$u/device/modalias\" ] && echo \"modalias=\$(cat \"\$u/device/modalias\")\"; done"
    log_command "UDC endpoint capabilities" sh -c "for e in /sys/class/udc/*/device/gadget/ep* /sys/kernel/debug/usb/*/ep*; do [ -e \"\$e\" ] || continue; echo ENDPOINT=\$e; [ -r \"\$e/maxpacket\" ] && echo \"maxpacket=\$(cat \"\$e/maxpacket\")\"; [ -r \"\$e/type\" ] && echo \"type=\$(cat \"\$e/type\")\"; done"
    [ -r /sys/kernel/debug/usb/devices ] && log_command "USB topology descriptors" cat /sys/kernel/debug/usb/devices
    [ -r /proc/bus/usb/devices ] && log_command "legacy USB topology descriptors" cat /proc/bus/usb/devices
    log_command "USB sysfs descriptors" sh -c "for d in /sys/bus/usb/devices/*; do [ -r \"\$d/idVendor\" ] || continue; echo DEVICE=\$d; for f in idVendor idProduct bcdUSB speed busnum devnum devpath manufacturer product serial bNumInterfaces; do [ -r \"\$d/\$f\" ] && echo \"\$f=\$(cat \"\$d/\$f\")\"; done; done"
    log_command "gadget modules available" sh -c "find /lib/modules/\$(uname -r) -type f 2>/dev/null | grep -Ei '/(g_|usb_f_|libcomposite|function)'"
    log "USB_GADGET_PROBE_COMPLETE: read_only=1 udc_rebound=0 modules_loaded=0"
}

file_md5() {
    md5sum "$1" 2>/dev/null | awk '{print $1}'
}

file_size() {
    ls -lndL "$1" 2>/dev/null | awk 'NR == 1 {print $5}'
}

file_inode() {
    ls -idL "$1" 2>/dev/null | awk 'NR == 1 {print $1}'
}

same_inode() {
    [ -e "$1" ] && [ -e "$2" ] && [ "$1" -ef "$2" ]
}

sh_quote() {
    printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"
}

flush_stage_logs() {
    [ -n "$STAGE_STATE" ] && [ -d "$STAGE_STATE" ] || return 0
    for fsl_part in rbp libs helpers gui deferred diag; do
        if [ -f "$STAGE_STATE/$fsl_part.log" ]; then
            cat "$STAGE_STATE/$fsl_part.log" >> "$LOG" 2>/dev/null
            rm -f "$STAGE_STATE/$fsl_part.log"
        fi
    done
}

cleanup_payload() {
    cd /
    if [ -n "$BG_PIDS" ]; then
        for cp_bg in $BG_PIDS; do
            kill "$cp_bg" 2>/dev/null
        done
        for cp_bg in $BG_PIDS; do
            wait "$cp_bg" 2>/dev/null
        done
        BG_PIDS=""
        rm -f "$RBP_NEXT" "$RBP_WRAP_NEXT" "$GUI_STAGE" "$GUI_STAGE".patch.*
        for cp_g in xz-doom doom1.wad xz-updater xz-runtime-smoke xz-pc-wave-receive xz-support; do
            rm -f "/dev/shm/$cp_g.next"
        done
    fi
    restore_stock_player
    if [ "$LOADER_LOCK_OWNED" = 1 ]; then
        rm -f "$APPLYING_FLAG"
        rmdir "$LOADER_LOCK" 2>/dev/null
    fi
    if [ "$PAYLOAD_HANDED_OFF" = 1 ]; then
        return 0
    fi
    flush_stage_logs
    [ -n "$STAGE_STATE" ] && rm -rf "$STAGE_STATE" 2>/dev/null
    if [ "$PAYLOAD_MOUNTED" = 1 ]; then
        umount -D "$PAYLOAD_ROOT" 2>>"$LOG" || return
    fi
    [ -z "$PAYLOAD_LOOP" ] || losetup -d "$PAYLOAD_LOOP" 2>>"$LOG"
    rmdir "$PAYLOAD_ROOT" 2>/dev/null
}

pin_own_payload() {
    # Firmware decryptors share /mnt/iso across USB partitions. A script may
    # remain open while a different image replaces that mount. Reopen only
    # this script's USB image at a private read-only mount before any wait.
    [ -f "$USB/autoexec.bin" ] || return 1
    mkdir "$PAYLOAD_ROOT" 2>>"$LOG" || return 1
    PAYLOAD_NOHASH=""
    if losetup 2>&1 | grep -q '\-N'; then PAYLOAD_NOHASH="-N"; fi
    for candidate in /dev/loop[0-7]; do
        losetup "$candidate" >/dev/null 2>&1 && continue
        if cat /usr/local/pdj/aes256.key | losetup -e aes $PAYLOAD_NOHASH -p 0 "$candidate" "$USB/autoexec.bin" >>"$LOG" 2>&1; then
            PAYLOAD_LOOP="$candidate"
            if mount -o ro "$PAYLOAD_LOOP" "$PAYLOAD_ROOT" >>"$LOG" 2>&1; then
                PAYLOAD_MOUNTED=1
                log "PAYLOAD_PINNED: image=$USB/autoexec.bin mount=$PAYLOAD_ROOT loop=$PAYLOAD_LOOP read_only=1"
                # Test images carry their shared build number ("0.6.1 r90") in build-label; releases have none.
                if [ -f "$PAYLOAD_ROOT/build-label" ]; then
                    log "XZ_MODS_BUILD: $(head -c 40 "$PAYLOAD_ROOT/build-label" | tr -cd '0-9A-Za-z. +-')"
                fi
                return 0
            fi
            losetup -d "$PAYLOAD_LOOP" 2>>"$LOG"
            PAYLOAD_LOOP=""
        fi
    done
    return 1
}

legacy_loader_running() { # [proc root] [shm root]
    # Early-boot legacy scripts release APPLYING_FLAG before their delayed
    # restart. Wait for that script as well so it cannot restart over us.
    # This runs before rbp on every boot, so nothing here may fork per process: one pipeline reads every command
    # line, and the shell alone first drops this loader and loaders with a pinned payload. That uses case and a
    # glob, not [ ]: busybox 1.20 can be built with [ as an external applet. The list is fixed before the
    # pipeline forks, so its own subshells, which still carry this script's arguments, are not in it.
    ll_proc="${1:-/proc}"
    ll_shm="${2:-/dev/shm}"
    ll_skip=" $$ "
    for ll_pinned in "$ll_shm"/xz-boot-payload-*/; do
        ll_pinned=${ll_pinned%/}
        ll_skip="$ll_skip${ll_pinned##*-} "
    done
    set --
    for proc_cmdline in "$ll_proc"/[0-9]*/cmdline; do
        other_pid=${proc_cmdline%/cmdline}
        other_pid=${other_pid##*/}
        case "$ll_skip" in *" $other_pid "*) continue ;; esac
        set -- "$@" "$proc_cmdline"
    done
    case "$#" in 0) return 1 ;; esac
    # head, not cat: its "==> file <==" headers keep a command line without a final NUL (a process that rewrote
    # its title) apart from the next one. No header can match the pattern.
    # What a finished loader of this kind (xz-loader-gen-*) leaves running does not count: its USB watcher runs for
    # 45 s, and a second stick waited all of them. A working one holds LOADER_LOCK, and its early-boot verifier checks
    # EARLY_BOOT_GEN_FILE before it restarts anything. Loaders 0.6 to 0.8 (xz-loader-<pid>) have no such check.
    head -n 1000000 "$@" 2>/dev/null | tr '\000' '\n' 2>/dev/null | grep -E '(^|/)autoexec\.sh$' 2>/dev/null |
        grep -qvE '/xz-loader-gen-[0-9]+/autoexec\.sh$' 2>/dev/null
}

acquire_loader_lock() {
    # Older loaders use only APPLYING_FLAG. Wait for them to finish instead
    # of dropping this newer payload, then serialize newer loaders too.
    busy_wait=0
    while [ "$busy_wait" -lt 90 ]; do
        if [ ! -f "$APPLYING_FLAG" ] && ! legacy_loader_running && mkdir "$LOADER_LOCK" 2>/dev/null; then
            LOADER_LOCK_OWNED=1
            touch "$APPLYING_FLAG"
            return 0
        fi
        [ "$busy_wait" != 0 ] || log "Waiting for the active USB loader to finish."
        sleep 1
        busy_wait=$((busy_wait+1))
    done
    log "FAILED: Active USB loader did not finish within 90 seconds; DJ process untouched."
    return 1
}

start_telnet() {
    if [ ! -f "$PAYLOAD_ROOT/enable_telnet" ]; then
        log "Telnet disabled by payload."
        return
    fi

    if netstat -lnt 2>/dev/null | grep -q ':2323 '; then
        log "Telnet already listening on TCP 2323."
        return
    fi

    # decrypt_autoexec.sh must unmount /mnt/iso after this script exits. The
    # daemon must not inherit /mnt/iso as its cwd or the unmount stays busy.
    (
        cd /
        exec telnetd -p 2323 -l /bin/sh
    ) >/tmp/xz_telnetd.log 2>&1 &
    TELNET_PID=$!
    tn_ticks=$(ticks_for_seconds 1)
    tn_i=0
    while [ "$tn_i" -lt "$tn_ticks" ]; do
        kill -0 "$TELNET_PID" 2>/dev/null || break
        awk 'NR > 1 && $4 == "0A" && substr($2, length($2) - 4) == ":0913" { f = 1; exit } END { exit !f }' /proc/net/tcp 2>/dev/null && break
        nap_200ms
        tn_i=$((tn_i + 1))
    done
    if kill -0 "$TELNET_PID" 2>/dev/null; then
        log "Telnet daemon alive (PID $TELNET_PID, TCP 2323, bind all interfaces)."
    else
        log "FAILED: telnetd exited; output follows."
        [ -f /tmp/xz_telnetd.log ] && cat /tmp/xz_telnetd.log >> "$LOG" 2>&1
    fi
}


# PRIVATE_AUTO_BRIDGE_BEGIN
stage_auto_bridge() {
    auto_root="/dev/shm/xz-auto-4bb9db00a2ab"
    [ ! -L "$auto_root" ] || return 1
    mkdir -p "$auto_root" || return 1
    [ "$(cd -P "$auto_root" && pwd -P)" = "$auto_root" ] || return 1
    [ ! -L "$auto_root/xz-auto-bridge" ] || return 1
    if [ ! -f "$auto_root/xz-auto-bridge" ] || [ "$(file_md5 "$auto_root/xz-auto-bridge")" != ff09ae2a229793f4b552e57d3e9a87ae ]; then
        rm -f "$auto_root/xz-auto-bridge.next"
        cp "$PAYLOAD_ROOT/tools/auto-bridge/xz-auto-bridge" "$auto_root/xz-auto-bridge.next" || { rm -f "$auto_root/xz-auto-bridge.next"; return 1; }
        if [ "$(file_md5 "$auto_root/xz-auto-bridge.next")" != ff09ae2a229793f4b552e57d3e9a87ae ]; then
            rm -f "$auto_root/xz-auto-bridge.next"
            return 1
        fi
        chmod 700 "$auto_root/xz-auto-bridge.next" || { rm -f "$auto_root/xz-auto-bridge.next"; return 1; }
        mv -f "$auto_root/xz-auto-bridge.next" "$auto_root/xz-auto-bridge" || { rm -f "$auto_root/xz-auto-bridge.next"; return 1; }
    fi
    [ ! -L "$auto_root/xz_hub_depth.ko" ] || return 1
    if [ ! -f "$auto_root/xz_hub_depth.ko" ] || [ "$(file_md5 "$auto_root/xz_hub_depth.ko")" != 5758787588f11479dbcca905f294ea69 ]; then
        rm -f "$auto_root/xz_hub_depth.ko.next"
        cp "$PAYLOAD_ROOT/tools/auto-bridge/xz_hub_depth.ko" "$auto_root/xz_hub_depth.ko.next" || { rm -f "$auto_root/xz_hub_depth.ko.next"; return 1; }
        if [ "$(file_md5 "$auto_root/xz_hub_depth.ko.next")" != 5758787588f11479dbcca905f294ea69 ]; then
            rm -f "$auto_root/xz_hub_depth.ko.next"
            return 1
        fi
        mv -f "$auto_root/xz_hub_depth.ko.next" "$auto_root/xz_hub_depth.ko" || { rm -f "$auto_root/xz_hub_depth.ko.next"; return 1; }
    fi
    [ ! -L "$auto_root/detach" ] || return 1
    if [ ! -f "$auto_root/detach" ] || [ "$(file_md5 "$auto_root/detach")" != ba080b47a9a12ec4dc11eb37807b0533 ]; then
        rm -f "$auto_root/detach.next"
        cp "$PAYLOAD_ROOT/tools/auto-bridge/detach" "$auto_root/detach.next" || { rm -f "$auto_root/detach.next"; return 1; }
        if [ "$(file_md5 "$auto_root/detach.next")" != ba080b47a9a12ec4dc11eb37807b0533 ]; then
            rm -f "$auto_root/detach.next"
            return 1
        fi
        chmod 700 "$auto_root/detach.next" || { rm -f "$auto_root/detach.next"; return 1; }
        mv -f "$auto_root/detach.next" "$auto_root/detach" || { rm -f "$auto_root/detach.next"; return 1; }
    fi
    chmod 700 "$auto_root/xz-auto-bridge" "$auto_root/detach" || return 1
}

start_auto_bridge() {
    auto_pid="$1"
    case "$auto_pid" in ''|*[!0-9]*) return 1;; esac
    auto_root="/dev/shm/xz-auto-4bb9db00a2ab"
    if [ -f /dev/shm/xz-four-deck/bridge.pid ]; then
        auto_owner=$(cat /dev/shm/xz-four-deck/bridge.pid)
        case "$auto_owner" in ''|*[!0-9]*) return 1;; esac
        if ! rbp_pid_gone "$auto_owner" /proc && kill -0 "$auto_owner" 2>/dev/null; then
            auto_command=$(tr '\000' ' ' < "/proc/$auto_owner/cmdline" 2>/dev/null)
            if [ "$auto_command" = "$auto_root/xz-auto-bridge --run $auto_pid " ]; then
                log "AUTO_BRIDGE: existing owner $auto_owner retained; see RAM status."
                return 0
            fi
            auto_prev_pid=""
            case "$auto_command" in
                "$auto_root/xz-auto-bridge --run "[0-9]*" ")
                    auto_prev_pid=${auto_command#"$auto_root/xz-auto-bridge --run "}
                    auto_prev_pid=${auto_prev_pid%" "}
                    ;;
            esac
            if [ -n "$auto_prev_pid" ] && [ "$auto_prev_pid" != "$auto_pid" ] && rbp_pid_gone "$auto_prev_pid" /proc; then
                : > /dev/shm/xz-four-deck/handoff 2>/dev/null
                kill -TERM "$auto_owner" 2>/dev/null
                auto_wait=0
                while ! rbp_pid_gone "$auto_owner" /proc && [ "$auto_wait" -lt 15 ]; do
                    nap_200ms
                    auto_wait=$((auto_wait + 1))
                done
                if ! rbp_pid_gone "$auto_owner" /proc; then
                    case "$(cat /dev/shm/xz-four-deck/status 2>/dev/null)" in
                        STOP_PENDING_DISCONNECT*)
                            kill -9 "$auto_owner" 2>/dev/null
                            auto_wait=0
                            while ! rbp_pid_gone "$auto_owner" /proc && [ "$auto_wait" -lt 10 ]; do
                                nap_200ms
                                auto_wait=$((auto_wait + 1))
                            done
                            rm -f /dev/shm/xz-four-deck/bridge.pid /dev/shm/xz-four-deck/usb-audio
                            : > /dev/shm/xz-four-deck/handoff 2>/dev/null
                            ;;
                    esac
                fi
            fi
            if ! rbp_pid_gone "$auto_owner" /proc && kill -0 "$auto_owner" 2>/dev/null; then
                log "AUTO_BRIDGE: another owner exists; startup refused."
                return 1
            fi
        fi
    fi
    stage_auto_bridge || return 1
    printf '%s\n' '#!/bin/sh' "exec nice -n 19 $auto_root/xz-auto-bridge --run $auto_pid > $auto_root/launch.log 2>&1" > "$auto_root/run.sh" || return 1
    "$auto_root/detach" "$auto_root/run.sh" || return 1
    log "AUTO_BRIDGE: requested for native PID=$auto_pid; RAM status is /dev/shm/xz-four-deck/status."
}
# PRIVATE_AUTO_BRIDGE_END

verify_running_rbp() {
    VERIFY_PID="$1"
    VERIFY_EXPECTED="$2"

    if [ -z "$VERIFY_PID" ] || ! kill -0 "$VERIFY_PID" 2>/dev/null; then
        log "FAILED: Patched rbp did not survive the verification delay."
        log_command "rbp launch output" cat /tmp/xz_rbp.log
        log_command "recent kernel messages" dmesg
        return 1
    fi

    EXE_PATH=$(readlink "/proc/$VERIFY_PID/exe" 2>/dev/null)
    if [ -n "$RBP_VERIFIED_INODE" ] && [ -n "$RBP_VERIFIED_MD5" ] &&
       [ "$RBP_VERIFIED_MD5" = "$VERIFY_EXPECTED" ] &&
       [ ! -f "$RBP_REAL" ] &&
       same_inode "/proc/$VERIFY_PID/exe" "$RBP" &&
       [ "$(file_inode "$RBP")" = "$RBP_VERIFIED_INODE" ]; then
        EXE_MD5="$RBP_VERIFIED_MD5"
        log "RUNTIME_PROOF: rbp PID=$VERIFY_PID exe=$EXE_PATH md5=$EXE_MD5 expected=$VERIFY_EXPECTED (inode-verified)"
    else
        EXE_MD5=$(file_md5 "/proc/$VERIFY_PID/exe")
        log "RUNTIME_PROOF: rbp PID=$VERIFY_PID exe=$EXE_PATH md5=$EXE_MD5 expected=$VERIFY_EXPECTED"
    fi
    if [ -n "$VERIFY_EXPECTED" ] && [ "$EXE_MD5" != "$VERIFY_EXPECTED" ]; then
        log "FAILED: Running rbp hash does not match the payload."
        return 1
    fi

    log "SUCCESS: Patched rbp survived and its executable hash matches the payload."
    if [ -f "$HOOK_RAM" ]; then
        if grep -F "$HOOK_RAM" "/proc/$VERIFY_PID/maps" >/dev/null 2>&1; then
            log "HOOK_RUNTIME_PROOF: PID=$VERIFY_PID loaded=$HOOK_RAM tcp=46705"
        else
            log "FAILED: VJ.Tools DirectFB hook is staged but not mapped into rbp."
            return 1
        fi
    fi
    if [ -n "$MODS_MODE" ] && ! grep -F "$MODS_RAM" "/proc/$VERIFY_PID/maps" >/dev/null 2>&1; then
        log "FAILED: Requested standalone mod runtime is not mapped."
        return 1
    fi
    start_auto_bridge "$VERIFY_PID" || log "AUTO_BRIDGE: startup refused; native playback retained."
    return 0
}

wait_for_rbp_ready() { # <pid> [max_seconds]
    wrr_pid="$1"
    wrr_max_s="${2:-5}"
    [ -n "$wrr_pid" ] || return 1
    wrr_ticks=$(ticks_for_seconds "$wrr_max_s")
    wrr_min_plain=$(ticks_for_seconds 1)
    wrr_i=0
    while [ "$wrr_i" -lt "$wrr_ticks" ]; do
        if ! kill -0 "$wrr_pid" 2>/dev/null; then
            return 1
        fi
        if [ "$(sed 's/.*) //' "/proc/$wrr_pid/stat" 2>/dev/null | cut -d' ' -f1)" = Z ]; then
            return 1
        fi
        if [ -f "$HOOK_RAM" ]; then
            if grep -F "$HOOK_RAM" "/proc/$wrr_pid/maps" >/dev/null 2>&1 &&
               { [ -z "$MODS_MODE" ] || grep -F "$MODS_RAM" "/proc/$wrr_pid/maps" >/dev/null 2>&1; } &&
               awk 'NR > 1 && $4 == "0A" && substr($2, length($2) - 4) == ":B671" { f = 1; exit } END { exit !f }' /proc/net/tcp 2>/dev/null; then
                return 0
            fi
        elif [ "$wrr_i" -ge "$wrr_min_plain" ] && [ -r "/proc/$wrr_pid/exe" ]; then
            return 0
        fi
        nap_200ms
        wrr_i=$((wrr_i + 1))
    done
    return 0
}

collect_rbp_options() {
    tsc_option=""
    joglcd_option=""
    nfs_options=""
    ti_tsc=""
    joglcd=""
    rootfs=""
    host_pc_port=""
    fw_env=$(fw_printenv 2>/dev/null)
    if [ -n "$fw_env" ]; then
        ti_tsc=$(printf '%s\n' "$fw_env" | sed -n 's/^ti_tsc=//p' | head -n 1)
        joglcd=$(printf '%s\n' "$fw_env" | sed -n 's/^joglcd=//p' | head -n 1)
        rootfs=$(printf '%s\n' "$fw_env" | sed -n 's/^rootfs=//p' | head -n 1)
        [ "$rootfs" = "nfs" ] && host_pc_port=$(printf '%s\n' "$fw_env" | sed -n 's/^lanhub_host_port=//p' | head -n 1)
    else
        ti_tsc=$(fw_printenv -n ti_tsc 2>/dev/null)
        joglcd=$(fw_printenv -n joglcd 2>/dev/null)
        rootfs=$(fw_printenv -n rootfs 2>/dev/null)
        [ "$rootfs" = "nfs" ] && host_pc_port=$(fw_printenv -n lanhub_host_port 2>/dev/null)
    fi
    [ "$ti_tsc" = "1" ] && tsc_option="-t"
    [ "$joglcd" = "rt" ] && joglcd_option="-r"
    [ "$rootfs" = "nfs" ] && nfs_options="-a -h$host_pc_port"
    RBP_OPTIONS_COLLECTED=1
}

# USB_COLDPLUG_BEGIN
# Replay mount notifications, never block-device events or mount commands.
usb_coldplug_watch() (
    cd / || exit 1
    cp_pid=$1
    cp_proc=${2:-/proc}
    cp_ram=${3:-/dev/shm}
    cp_limit=${4:-45}
    cp_interval=${5:-1}
    case "$cp_pid" in ''|*[!0-9]*) exit 1;; esac
    cp_birth=$(sed 's/.*) //' "$cp_proc/$cp_pid/stat" 2>/dev/null | awk '{print $20}')
    [ -n "$cp_birth" ] || exit 1
    cp_state="$cp_ram/usb-coldplug-$cp_pid-$cp_birth"
    mkdir -p "$cp_state" || exit 1
    mkdir "$cp_state/lock" 2>/dev/null || exit 0
    trap 'rmdir "$cp_state/lock" 2>/dev/null' 0
    cp_attempt=0
    cp_start=$(awk '{printf "%.0f", $1 * 1000}' "$cp_proc/uptime")
    while [ "$cp_attempt" -lt "$cp_limit" ]; do
        cp_attempt=$((cp_attempt + 1))
        cp_current=$(sed 's/.*) //' "$cp_proc/$cp_pid/stat" 2>/dev/null | awk '{print $20}')
        if [ "$cp_current" != "$cp_birth" ]; then
            echo "USB_COLDPLUG: pid=$cp_pid attempt=$cp_attempt result=process-exited"
            exit 0
        fi
        cp_now=$(awk '{printf "%.0f", $1 * 1000}' "$cp_proc/uptime")
        cp_elapsed=$((cp_now - cp_start))
        cp_ready=$(ls -l "$cp_proc/$cp_pid/fd" 2>/dev/null | awk '
            $NF == "/proc/udev_usb1" {printf "usb1 "}
            $NF == "/proc/udev_usb2" {printf "usb2 "}')
        echo "USB_COLDPLUG: pid=$cp_pid attempt=$cp_attempt ready=[$cp_ready] elapsed_ms=$cp_elapsed"
        # Snapshot once per pass. Validate both names before any proc write.
        cp_mounts=$(sort -u "$cp_proc/mounts")
        # Replay only what the player missed: the mounts present when it first reads a slot. A mount that appears
        # later gets the stock chain's own notice (mount, serial, decrypt, then the notice), so a replay would be a
        # second "mount" on the node. Stock rbp reads a node with one read() and takes everything after "mount" as
        # the path; the notices have no newline, so two pending at once become one bad path and the slot stays
        # dead until the stick is re-inserted (GitHub #6: USB 2 at boot, when its chain ran after the restart).
        for cp_slot in $cp_ready; do
            [ ! -f "$cp_state/initial-$cp_slot" ] || continue
            printf '%s\n' "$cp_mounts" | awk -v s="/media/$cp_slot/" \
                '$1 ~ /^\/dev\/sd/ {d = substr($1, 6); if ($2 == s d) print d}' > "$cp_state/initial-$cp_slot"
            echo "USB_COLDPLUG: pid=$cp_pid slot=$cp_slot first-ready attempt=$cp_attempt missed=[$(tr '\n' ' ' < "$cp_state/initial-$cp_slot")]"
        done
        printf '%s\n' "$cp_mounts" | while read -r cp_source cp_mount cp_type cp_options cp_dump cp_pass; do
            cp_dev=${cp_source#/dev/}
            case "$cp_source" in /dev/sd*) ;; *) continue;; esac
            case "$cp_dev" in *[!a-z0-9]*) continue;; esac
            case "$cp_mount" in
                /media/usb1/"$cp_dev") cp_slot=usb1;;
                /media/usb2/"$cp_dev") cp_slot=usb2;;
                *) continue;;
            esac
            case " $cp_ready " in *" $cp_slot "*) ;; *) continue;; esac
            cp_notice="$cp_state/$cp_slot-$cp_dev"
            [ ! -f "$cp_notice" ] || continue
            # -F: the unit's busybox 1.20 grep -x without -F matched nothing (measured 2026-11-25: every missed mount
            # was skipped, the relaunched player came up without its stick)
            if ! grep -qxF "$cp_dev" "$cp_state/initial-$cp_slot" 2>/dev/null; then
                : > "$cp_notice"
                echo "USB_COLDPLUG: dev=$cp_dev action=none slot=$cp_slot result=left-to-stock-notice mounted_after_ms=$cp_elapsed attempt=$cp_attempt"
                continue
            fi
            # Redirection must never create a substitute for a missing proc node.
            [ -e "$cp_proc/udev_$cp_slot" ] || continue
            if printf 'mount %s' "$cp_mount" > "$cp_proc/udev_$cp_slot"; then
                : > "$cp_notice"
                echo "USB_COLDPLUG: dev=$cp_dev action=mount slot=$cp_slot result=notified mounted_after_ms=$cp_elapsed attempt=$cp_attempt"
            else
                echo "USB_COLDPLUG: dev=$cp_dev action=mount slot=$cp_slot result=write-failed mounted_after_ms=$cp_elapsed attempt=$cp_attempt"
            fi
        done
        [ "$cp_attempt" -ge "$cp_limit" ] || sleep "$cp_interval"
    done
    echo "USB_COLDPLUG: pid=$cp_pid result=watch-complete attempts=$cp_attempt"
)

usb_coldplug_start() {
    # Do not hold the udev RUN chain while waiting for later partition mounts.
    (usb_coldplug_watch "$1") </dev/null >>/dev/shm/xz-usb-coldplug.log 2>&1 &
}
# USB_COLDPLUG_END

# EDB_REGISTRY_BEGIN
# Pro DJ Link browsing (GitHub #6): stock rbp registers its database server as "RemoteDBServer" with the
# eXtremeDB registry daemon on TCP 12523. Stock apl_start starts that daemon ($EDB_BIN/edb_streamd) before rbp; an
# rbp that finds none starts one itself, once (fork, then exec of $EDB_BIN/edb_streamd). Either outlives rbp. The
# daemon answers a second registration under a name it already holds with the old port (edb_demon_main), so a
# player started after the first was killed never gets a database server: the registry keeps pointing at the dead
# player's port and other players freeze when they browse this unit's USB. Stock rbp stops the daemon itself on
# link-down ($EDB_BIN/kill_daemon); a killed rbp cannot. Before starting a player, stop a registry the dead one left
# behind, then start a new one as apl_start does (start_edb_registry).
edb_registry_pids() ( # [proc root] [port]: PIDs holding a listening TCP socket on the port
    er_proc=${1:-/proc}
    er_port=:$(printf '%04X' "${2:-12523}")
    er_inodes=$(awk -v p="$er_port" 'NR > 1 && $4 == "0A" && substr($2, length($2) - 4) == p {printf "%s ", $10}' \
        "$er_proc/net/tcp" 2>/dev/null)
    [ -n "$er_inodes" ] || exit 0
    # One ls for every descriptor, not one per process: this runs on each boot. -d keeps ls out of directories.
    ls -ld "$er_proc"/[0-9]*/fd/* 2>/dev/null | awk -v want="$er_inodes" '
        BEGIN {n = split(want, w, " "); for (i = 1; i <= n; i++) sock["socket:[" w[i] "]"] = 1}
        ($NF in sock) {n = split($(NF - 2), part, "/"); pid = part[n - 2]; if (!(pid in seen)) {seen[pid] = 1; print pid}}'
)

rbp_pid_gone() { # <pid> <proc root>: a zombie, or reaped since pidof listed it
    # An empty state alone used to count as running: a killed player reaped between pidof and the read looked alive,
    # and stop_stale_edb_registry left its registry up. Unit session.txt: "a player is running" in the same second
    # as the kill, in 11 of 12 boots.
    case "$(sed 's/.*) //' "$2/$1/stat" 2>/dev/null | cut -d' ' -f1)" in
        Z) return 0 ;;
        '') [ ! -e "$2/$1/stat" ] ;;
        *) return 1 ;;
    esac
}

live_player() { # a running rbp, not a zombie a dead one leaves until its parent reaps it (busybox pidof lists those)
    lp_proc="${1:-/proc}"
    for lp_pid in $(pidof rbp 2>/dev/null); do
        rbp_pid_gone "$lp_pid" "$lp_proc" || return 0
    done
    return 1
}

# LIVE_INSERT_BEGIN
BOOT_WINDOW_S=40

read_uptime_s() { # [proc root]: whole seconds in UPTIME_S, without a fork; huge when unreadable, so never "booting"
    UPTIME_S=""
    { read -r UPTIME_S ru_rest; } 2>/dev/null < "${1:-/proc}/uptime"
    UPTIME_S=${UPTIME_S%%.*}
    case "$UPTIME_S" in ''|*[!0-9]*) UPTIME_S=999999 ;; esac
}

live_insert_should_defer() { # <payload_root> <applied_flag> [proc_root] [boot_window_s]
    li_payload="$1"
    li_applied="$2"
    li_proc="${3:-/proc}"
    li_window="${4:-$BOOT_WINDOW_S}"
    li_policy=$(head -n 1 "$li_payload/live-insert" 2>/dev/null | tr -cd 'a-z')
    [ "$li_policy" = "now" ] && return 1
    [ -n "$li_policy" ] || li_policy="wait"
    live_player "$li_proc" || return 1
    if [ -f "$li_applied" ]; then
        log "LIVE_INSERT_DEFER: another XZ Mods runtime is already running; leaving playback untouched until next power cycle (policy=$li_policy)."
        return 0
    fi
    read_uptime_s "$li_proc"
    li_up=$UPTIME_S
    if [ "$li_up" -gt "$li_window" ]; then
        log "LIVE_INSERT_DEFER: player already running (uptime=${li_up}s > ${li_window}s); leaving playback untouched until next power cycle (policy=$li_policy)."
        return 0
    fi
    return 1
}
# LIVE_INSERT_END

stop_stale_edb_registry() { # [proc root] [port]
    # Called right after killall -9 rbp: a killed player takes more than a second to go (measured on the unit,
    # 2026-11-25: still listed 1 s after the kill, so the first version of this left the stale registry alone).
    er_mode="${SHORT_SLEEP_MODE:-}"
    if [ -z "$er_mode" ]; then
        er_mode="int"
        if usleep 10000 2>/dev/null; then
            er_mode="usleep"
        elif sleep 0.01 2>/dev/null; then
            er_mode="float"
        fi
    fi
    er_scale=5
    [ "$er_mode" = int ] && er_scale=1
    er_player_max=$(( ${XZ_EDB_PLAYER_WAIT:-10} * er_scale ))
    er_wait=0
    while live_player && [ "$er_wait" -lt "$er_player_max" ]; do
        case "$er_mode" in
            usleep) usleep 200000 ;;
            float)  sleep 0.2 ;;
            *)      sleep 1 ;;
        esac
        er_wait=$((er_wait + 1))
    done
    if live_player; then
        log "EDB_REGISTRY: a player is running; its registry is left alone."
        return 0
    fi
    er_pids=$(edb_registry_pids "$@")
    if [ -z "$er_pids" ]; then
        log "EDB_REGISTRY: no registry left behind."
        return 0
    fi
    kill -TERM $er_pids 2>/dev/null
    er_left=$er_pids
    er_term_max=$(( 3 * er_scale ))
    er_wait=0
    while [ -n "$er_left" ] && [ "$er_wait" -lt "$er_term_max" ]; do
        case "$er_mode" in
            usleep) usleep 200000 ;;
            float)  sleep 0.2 ;;
            *)      sleep 1 ;;
        esac
        er_wait=$((er_wait + 1))
        er_next=""
        for er_pid in $er_left; do
            [ -d "${1:-/proc}/$er_pid" ] && er_next="$er_next $er_pid"
        done
        er_left=$er_next
    done
    [ -z "$er_left" ] || kill -KILL $er_left 2>/dev/null
    log "EDB_REGISTRY: stopped the registry the previous player left (PID(s)$(printf ' %s' $er_pids), TCP ${2:-12523})."
}

start_edb_registry() {
    # The new player must find a daemon, as at a stock boot: one that finds none forks itself (edb_demon_start
    # 0x38dba4) with its whole memory, waits a second, and without EDB_BIN the copy never execs but stays as the
    # daemon, a second ./rbp for the whole power-on. Not waited for: the daemon listens long before the player has
    # started up. If another registry kept the port, this one exits by itself.
    if [ ! -x "$EDB_BIN/edb_streamd" ]; then
        log "EDB_REGISTRY: $EDB_BIN/edb_streamd is missing; the player starts its own."
        return 0
    fi
    # Core 0, as in apl_start. No descriptor of the udev RUN chain may stay open in it.
    taskset 0x1 "$EDB_BIN/edb_streamd" </dev/null >/dev/null 2>&1 &
    log "EDB_REGISTRY: started $EDB_BIN/edb_streamd (PID $!)."
}
# EDB_REGISTRY_END

live_player_pid() { # [proc_root]: print first non-zombie rbp PID
    lpp_proc="${1:-/proc}"
    for lpp_pid in $(pidof rbp 2>/dev/null); do
        if ! rbp_pid_gone "$lpp_pid" "$lpp_proc"; then
            echo "$lpp_pid"
            return 0
        fi
    done
    return 1
}

rbp_is_hooked_and_verified() { # <pid> [proc_root]
    rhv_pid="$1"
    rhv_proc="${2:-/proc}"
    [ -n "$rhv_pid" ] && kill -0 "$rhv_pid" 2>/dev/null || return 1
    [ "$(sed 's/.*) //' "$rhv_proc/$rhv_pid/stat" 2>/dev/null | cut -d' ' -f1)" != Z ] || return 1
    if [ -f "$HOOK_RAM" ]; then
        grep -F "$HOOK_RAM" "$rhv_proc/$rhv_pid/maps" >/dev/null 2>&1 || return 1
    fi
    if [ -n "$MODS_MODE" ]; then
        grep -F "$MODS_RAM" "$rhv_proc/$rhv_pid/maps" >/dev/null 2>&1 || return 1
    fi
    if [ -n "$RBP_VERIFIED_INODE" ] && [ ! -f "$RBP_REAL" ] &&
       same_inode "$rhv_proc/$rhv_pid/exe" "$RBP" &&
       [ "$(file_inode "$RBP")" = "$RBP_VERIFIED_INODE" ]; then
        return 0
    fi
    [ -n "$SOURCE_MD5" ] && [ "$(file_md5 "$rhv_proc/$rhv_pid/exe")" = "$SOURCE_MD5" ]
}

# EARLY_STOP_BEGIN
# Stock apl_start starts rbp and only then attaches the USB-A hub, so on a normal boot the player is already up when
# this loader runs (unit session.txt: every one of 22 cold boots replaced a running player, none got here first).
# That player is always replaced, so stop it before staging: its teardown overlaps the copies and it no longer
# competes with them for the cores and the UBIFS image pack. Only inside the boot window, only the first load of
# this power-on, and only the untouched stock player. Every other case keeps the player until staging is verified.
stop_stock_player_early() { # [proc root]
    ses_proc="${1:-/proc}"
    # A hook in RAM or an applied flag means a loader ran before this one: that player may not be the stock one.
    [ ! -f "$APPLIED_FLAG" ] && [ ! -f "$HOOK_RAM" ] && [ ! -f "$RBP_REAL" ] && [ -x "$RBP" ] || return 1
    read_uptime_s "$ses_proc"
    [ "$UPTIME_S" -le "$BOOT_WINDOW_S" ] || return 1
    ses_pid=$(live_player_pid "$ses_proc") || return 1
    [ "$(readlink "$ses_proc/$ses_pid/exe" 2>/dev/null)" = "$RBP" ] || return 1
    # Set first: a signal right after the kill must still bring a player back.
    STOCK_STOPPED=1
    if ! kill -9 "$ses_pid" 2>/dev/null; then
        STOCK_STOPPED=0
        return 1
    fi
    log "Boot window: stopped stock rbp PID $ses_pid before staging (uptime=${UPTIME_S}s)."
    # The wait for the dead player and the stop of its registry overlap staging; launch_runtime_rbp joins this.
    ( stop_stale_edb_registry ) &
    STOCK_EDB_PID=$!
    return 0
}

restore_stock_player() {
    # Called on every loader exit. The loader leaves a working player when a load fails: if it stopped the stock one
    # and never started a replacement, start $RBP again (still the stock binary until staging is verified), unhooked.
    [ "$STOCK_STOPPED" = 1 ] || return 0
    log "Boot window: the load did not complete; starting the player again without mods."
    rm -f "$HOOK_RAM" "$MODS_RAM"
    MODS_MODE=""
    launch_runtime_rbp || log "FAILED: Could not start the player again."
}
# EARLY_STOP_END

install_rbp_coldboot_wrapper() {
    # RAM-only self-replacing tmpfs wrapper for cold boot: stages the verified ELF at RBP_REAL
    # and places a tiny POSIX wrapper at RBP so apl_start launches the first (and only) rbp
    # directly with LD_PRELOAD + XZ_MODS_* env vars. On first invocation, the wrapper atomically
    # renames RBP_REAL back over RBP before exec'ing RBP, so /proc/$PID/exe == /root/pdj/rbp.
    [ -f "$RBP_NEXT" ] || return 1
    [ -f "$HOOK_RAM" ] || return 1
    rm -f "$RBP_WRAP_NEXT" "$RBP_WRAP_FIRED"
    : > "$RBP_WRAP_NEXT" 2>>"$LOG" || return 1
    wrap_inode=$(file_inode "$RBP_WRAP_NEXT")
    if [ -z "$wrap_inode" ]; then
        rm -f "$RBP_WRAP_NEXT"
        return 1
    fi

    q_rbp=$(sh_quote "$RBP")
    q_real=$(sh_quote "$RBP_REAL")
    q_fired=$(sh_quote "$RBP_WRAP_FIRED")
    q_usb=$(sh_quote "$USB")
    if [ -n "$MODS_MODE" ]; then
        wrap_observe=0
        wrap_ui=1
        [ "$MODS_MODE" = observer ] && wrap_observe=1 && wrap_ui=0
        q_preload=$(sh_quote "$HOOK_RAM:$MODS_RAM")
        q_boot_rt=$(sh_quote "$MODS_EXPECTED:$MODS_MODE")
        cat > "$RBP_WRAP_NEXT" <<EOF
#!/bin/sh
rbp_replaced=0
if [ -x $q_real ] && mv -f $q_real $q_rbp 2>/dev/null; then
    rbp_replaced=1
fi
: > $q_fired 2>/dev/null
if [ "\$rbp_replaced" != 1 ] && [ ! -x $q_real ]; then
    if [ ! -x $q_rbp ] || [ "\$(ls -idL $q_rbp 2>/dev/null | awk 'NR==1{print \$1}')" = "$wrap_inode" ]; then
        exit 127
    fi
    rbp_replaced=1
fi
export XZ_MODS_USB=$q_usb
export XZ_MODS_DECK_INPUT_TRACE=1
export XZ_MODS_ENABLE=1
export XZ_MODS_OBSERVER=$wrap_observe
export XZ_MODS_UI=$wrap_ui
export XZ_MODS_STEMS=1
export XZ_MODS_KEYSHIFT=$wrap_ui
export XZ_MODS_NATIVE_VIEW=$wrap_ui
export XZ_MODS_SHELL=$wrap_ui
export XZ_MODS_SETTINGS_READONLY=1
export XZ_MODS_BOOT_RUNTIME=$q_boot_rt
export LD_PRELOAD=$q_preload
if [ "\$rbp_replaced" = 1 ]; then
    if [ "\$0" = "./rbp" ] && [ -x ./rbp ] && [ "./rbp" -ef $q_rbp ]; then
        exec ./rbp "\$@"
    fi
    exec $q_rbp "\$@"
fi
exec $q_real "\$@"
EOF
    else
        q_preload=$(sh_quote "$HOOK_RAM")
        cat > "$RBP_WRAP_NEXT" <<EOF
#!/bin/sh
rbp_replaced=0
if [ -x $q_real ] && mv -f $q_real $q_rbp 2>/dev/null; then
    rbp_replaced=1
fi
: > $q_fired 2>/dev/null
if [ "\$rbp_replaced" != 1 ] && [ ! -x $q_real ]; then
    if [ ! -x $q_rbp ] || [ "\$(ls -idL $q_rbp 2>/dev/null | awk 'NR==1{print \$1}')" = "$wrap_inode" ]; then
        exit 127
    fi
    rbp_replaced=1
fi
export XZ_MODS_USB=$q_usb
export XZ_MODS_DECK_INPUT_TRACE=1
export LD_PRELOAD=$q_preload
if [ "\$rbp_replaced" = 1 ]; then
    if [ "\$0" = "./rbp" ] && [ -x ./rbp ] && [ "./rbp" -ef $q_rbp ]; then
        exec ./rbp "\$@"
    fi
    exec $q_rbp "\$@"
fi
exec $q_real "\$@"
EOF
    fi
    if [ "$(file_inode "$RBP_WRAP_NEXT")" != "$wrap_inode" ] || ! chmod 755 "$RBP_WRAP_NEXT" 2>>"$LOG"; then
        rm -f "$RBP_WRAP_NEXT"
        return 1
    fi
    if ! mv -f "$RBP_NEXT" "$RBP_REAL" 2>>"$LOG"; then
        rm -f "$RBP_WRAP_NEXT"
        return 1
    fi
    if ! mv -f "$RBP_WRAP_NEXT" "$RBP" 2>>"$LOG"; then
        mv -f "$RBP_REAL" "$RBP" 2>>"$LOG"
        rm -f "$RBP_WRAP_NEXT"
        return 1
    fi
    RBP_WRAPPER_INSTALLED=1
    return 0
}

wait_for_coldboot_wrapper_exec() { # <pid> [proc_root] [max_seconds]
    wcw_pid="$1"
    wcw_proc="${2:-/proc}"
    wcw_max_s="${3:-3}"
    [ -n "$wcw_pid" ] || return 1
    wcw_ticks=$(ticks_for_seconds "$wcw_max_s")
    wcw_i=0
    while [ "$wcw_i" -lt "$wcw_ticks" ]; do
        kill -0 "$wcw_pid" 2>/dev/null || return 1
        wcw_exe=$(readlink "$wcw_proc/$wcw_pid/exe" 2>/dev/null)
        if [ "$wcw_exe" = "$RBP" ] && [ ! -f "$RBP_REAL" ]; then
            return 0
        fi
        case "$wcw_exe" in
            *" (deleted)")
                [ ! -f "$RBP_WRAP_FIRED" ] && return 1
                ;;
        esac
        nap_200ms
        wcw_i=$((wcw_i + 1))
    done
    [ -f "$RBP_WRAP_FIRED" ] || [ ! -f "$RBP_REAL" ]
}

launch_runtime_rbp() {
    if [ -f "$RBP_REAL" ]; then
        mv -f "$RBP_REAL" "$RBP" 2>>"$LOG" || return 1
    fi
    rm -f "$RBP_WRAP_NEXT"
    [ "$RBP_OPTIONS_COLLECTED" = 1 ] || collect_rbp_options
    if [ -n "$STOCK_EDB_PID" ]; then
        wait "$STOCK_EDB_PID" 2>/dev/null
        STOCK_EDB_PID=""
    fi
    stop_stale_edb_registry
    cd /root/pdj || return 1
    start_edb_registry
    if [ -f "$HOOK_RAM" ]; then
        if [ -n "$MODS_MODE" ]; then
            MODS_OBSERVE=0
            MODS_UI=1
            [ "$MODS_MODE" = observer ] && MODS_OBSERVE=1 && MODS_UI=0
            LD_PRELOAD="$HOOK_RAM:$MODS_RAM" XZ_MODS_ENABLE=1 XZ_MODS_OBSERVER="$MODS_OBSERVE" XZ_MODS_UI="$MODS_UI" XZ_MODS_STEMS=1 \
                XZ_MODS_KEYSHIFT="$MODS_UI" XZ_MODS_NATIVE_VIEW="$MODS_UI" XZ_MODS_SHELL="$MODS_UI" XZ_MODS_SETTINGS_READONLY=1 XZ_MODS_BOOT_RUNTIME="$MODS_EXPECTED:$MODS_MODE" \
                ./rbp $tsc_option $joglcd_option $nfs_options >/tmp/xz_rbp.log 2>&1 &
        else
            LD_PRELOAD="$HOOK_RAM" ./rbp $tsc_option $joglcd_option $nfs_options >/tmp/xz_rbp.log 2>&1 &
        fi
        RBP_LAUNCH_PID=$!
        log "Launched hooked rbp PID=$RBP_LAUNCH_PID flags=[$tsc_option $joglcd_option $nfs_options] receiver=tcp46705."
    else
        ./rbp $tsc_option $joglcd_option $nfs_options >/tmp/xz_rbp.log 2>&1 &
        RBP_LAUNCH_PID=$!
        log "Launched candidate rbp PID=$RBP_LAUNCH_PID flags=[$tsc_option $joglcd_option $nfs_options]."
    fi
    STOCK_STOPPED=0
    usb_coldplug_start "$RBP_LAUNCH_PID"
    return 0
}

stage_verified_file() { # <src> <dest> <expected_md5> <mode>
    svf_src="$1"
    svf_dest="$2"
    svf_expected="$3"
    svf_mode="$4"
    svf_next="$svf_dest.next"
    [ -n "$svf_expected" ] || return 1
    rm -f "$svf_next"
    cp "$svf_src" "$svf_next" 2>>"$LOG" || { rm -f "$svf_next"; return 1; }
    if [ "$(file_md5 "$svf_next")" != "$svf_expected" ]; then
        rm -f "$svf_next"
        return 1
    fi
    chmod "$svf_mode" "$svf_next" || { rm -f "$svf_next"; return 1; }
    mv -f "$svf_next" "$svf_dest" || { rm -f "$svf_next"; return 1; }
    return 0
}

stage_network_tools() {
    # Validate both staged members against their manifests before publishing either helper.
    for NETWORK_FILE in xz-network-udhcpc xz-network-lease-event; do
        NETWORK_SOURCE="$PAYLOAD_ROOT/tools/$NETWORK_FILE"
        NETWORK_EXPECTED=$(awk 'NR == 1 {print $1}' "$NETWORK_SOURCE.md5" 2>/dev/null)
        rm -f "$NETWORK_TOOLS_RAM/$NETWORK_FILE.next"
        if [ -z "$NETWORK_EXPECTED" ] ||
           ! cp "$NETWORK_SOURCE" "$NETWORK_TOOLS_RAM/$NETWORK_FILE.next" 2>>"$LOG" ||
           [ "$(file_md5 "$NETWORK_TOOLS_RAM/$NETWORK_FILE.next")" != "$NETWORK_EXPECTED" ] ||
           ! chmod 700 "$NETWORK_TOOLS_RAM/$NETWORK_FILE.next"; then
            rm -f "$NETWORK_TOOLS_RAM/xz-network-udhcpc.next" "$NETWORK_TOOLS_RAM/xz-network-lease-event.next"
            return 1
        fi
    done
    for NETWORK_FILE in xz-network-udhcpc xz-network-lease-event; do
        if ! mv -f "$NETWORK_TOOLS_RAM/$NETWORK_FILE.next" "$NETWORK_TOOLS_RAM/$NETWORK_FILE"; then
            rm -f "$NETWORK_TOOLS_RAM/xz-network-udhcpc.next" "$NETWORK_TOOLS_RAM/xz-network-lease-event.next"
            return 1
        fi
    done
    log "NETWORK_TOOLS_STAGED: DHCP is idle until on-device Apply."
}

# Optional Pro DJ Link helper for DECK 3/4 (mods/djlink_runtime.h). The player starts it only while
# the PRO DJ LINK DECKS 3/4 setting is on. A missing or mismatching member leaves the setting showing
# HELPER MISSING; it never stops the load.
stage_djlink_helper() {
    DJLINK_SOURCE="$PAYLOAD_ROOT/tools/xz-djlink"
    [ -f "$DJLINK_SOURCE" ] || return 0
    DJLINK_EXPECTED=$(awk 'NR == 1 {print $1}' "$DJLINK_SOURCE.md5" 2>/dev/null)
    if [ -z "$DJLINK_EXPECTED" ]; then
        log "DJLINK: helper hash manifest missing; not staged."
        return 0
    fi
    if [ -L "$DJLINK_RAM" ] || ! mkdir -p "$DJLINK_RAM" || [ "$(cd -P "$DJLINK_RAM" && pwd -P)" != "$DJLINK_RAM" ]; then
        log "DJLINK: $DJLINK_RAM is not a plain directory; not staged."
        return 0
    fi
    if ! stage_verified_file "$DJLINK_SOURCE" "$DJLINK_RAM/xz-djlink" "$DJLINK_EXPECTED" 700; then
        log "DJLINK: helper copy failed its check; not staged."
        return 0
    fi
    log "DJLINK_STAGED: md5=$DJLINK_EXPECTED; it starts only with PRO DJ LINK DECKS 3/4 on."
}

# Optional Ableton Link helper (mods/link_runtime.h, GPL-2.0-or-later, source shipped beside the release). The
# player starts it only while ABLETON LINK is ENABLED. A missing or mismatching member leaves the setting showing
# HELPER MISSING; it never stops the load.
stage_link_helper() {
    LINK_SOURCE="$PAYLOAD_ROOT/tools/xz-link-peer"
    [ -f "$LINK_SOURCE" ] || return 0
    LINK_EXPECTED=$(awk 'NR == 1 {print $1}' "$LINK_SOURCE.md5" 2>/dev/null)
    if [ -z "$LINK_EXPECTED" ]; then
        log "ABLETON LINK: helper hash manifest missing; not staged."
        return 0
    fi
    if [ -L "$LINK_RAM" ] || ! mkdir -p "$LINK_RAM" || [ "$(cd -P "$LINK_RAM" && pwd -P)" != "$LINK_RAM" ]; then
        log "ABLETON LINK: $LINK_RAM is not a plain directory; not staged."
        return 0
    fi
    if ! stage_verified_file "$LINK_SOURCE" "$LINK_RAM/xz-link-peer" "$LINK_EXPECTED" 700; then
        log "ABLETON LINK: helper copy failed its check; not staged."
        return 0
    fi
    log "ABLETON_LINK_STAGED: md5=$LINK_EXPECTED; it starts only with ABLETON LINK enabled."
}

# Optional live stems helper (mods/live_stems.h). The player starts it only while the MODS setting LIVE STEMS
# (experimental, on by default) is on. A missing or mismatching member leaves the setting showing "helper missing";
# it never stops the load.
stage_livestems_helper() {
    LIVESTEMS_SOURCE="$PAYLOAD_ROOT/tools/xz-livestems"
    [ -f "$LIVESTEMS_SOURCE" ] || return 0
    LIVESTEMS_EXPECTED=$(awk 'NR == 1 {print $1}' "$LIVESTEMS_SOURCE.md5" 2>/dev/null)
    if [ -z "$LIVESTEMS_EXPECTED" ]; then
        log "LIVE STEMS: helper hash manifest missing; not staged."
        return 0
    fi
    if [ -L "$LIVESTEMS_RAM" ] || ! mkdir -p "$LIVESTEMS_RAM" || [ "$(cd -P "$LIVESTEMS_RAM" && pwd -P)" != "$LIVESTEMS_RAM" ]; then
        log "LIVE STEMS: $LIVESTEMS_RAM is not a plain directory; not staged."
        return 0
    fi
    if ! stage_verified_file "$LIVESTEMS_SOURCE" "$LIVESTEMS_RAM/xz-livestems" "$LIVESTEMS_EXPECTED" 700; then
        log "LIVE STEMS: helper copy failed its check; not staged."
        return 0
    fi
    log "LIVESTEMS_STAGED: md5=$LIVESTEMS_EXPECTED; it starts only with LIVE STEMS on."
}

stage_rbp_binary() {
    EXPECTED_MD5=$(awk 'NR == 1 {print $1}' "$EXPECTED_MD5_FILE" 2>/dev/null)
    rm -f "$RBP_NEXT"
    if ! cp "$SOURCE_RBP" "$RBP_NEXT" 2>>"$LOG"; then
        log "FAILED: Could not stage patched rbp in tmpfs."
        rm -f "$RBP_NEXT"
        return 1
    fi
    chmod 755 "$RBP_NEXT" || { rm -f "$RBP_NEXT"; return 1; }
    STAGED_MD5=$(file_md5 "$RBP_NEXT")
    if [ -n "$EXPECTED_MD5" ]; then
        SOURCE_MD5="$STAGED_MD5"
        log "Payload rbp: bytes=$(file_size "$RBP_NEXT") md5=$STAGED_MD5 expected=$EXPECTED_MD5"
        if [ "$STAGED_MD5" != "$EXPECTED_MD5" ]; then
            log "FAILED: Staged rbp hash does not match its build manifest ($STAGED_MD5 != $EXPECTED_MD5)."
            rm -f "$RBP_NEXT"
            return 1
        fi
    else
        SOURCE_MD5=$(file_md5 "$SOURCE_RBP")
        log "Payload rbp: bytes=$(file_size "$RBP_NEXT") md5=$SOURCE_MD5 expected="
        if [ "$STAGED_MD5" != "$SOURCE_MD5" ]; then
            log "FAILED: Staged rbp hash mismatch ($STAGED_MD5 != $SOURCE_MD5)."
            rm -f "$RBP_NEXT"
            return 1
        fi
    fi
    printf '%s\n' "$SOURCE_MD5" > "$STAGE_STATE/rbp.md5" || return 1
    printf '%s\n' "$(file_inode "$RBP_NEXT")" > "$STAGE_STATE/rbp.inode" || return 1
    : > "$STAGE_STATE/rbp.ok"
    return 0
}

stage_core_libs() {
    if [ -f "$SOURCE_FB_TOOL" ]; then
        rm -f "$FB_TOOL_RAM.next"
        if cp "$SOURCE_FB_TOOL" "$FB_TOOL_RAM.next" 2>>"$LOG" &&
           chmod 755 "$FB_TOOL_RAM.next" &&
           mv -f "$FB_TOOL_RAM.next" "$FB_TOOL_RAM"; then
            log "Staged volatile framebuffer helper: $FB_TOOL_RAM md5=$(file_md5 "$FB_TOOL_RAM")"
        else
            rm -f "$FB_TOOL_RAM.next"
            log "FAILED: Could not stage framebuffer helper."
            return 1
        fi
    fi

    if [ -f "$SOURCE_HOOK" ]; then
        HOOK_EXPECTED_MD5=$(awk 'NR == 1 {print $1}' "$EXPECTED_HOOK_MD5_FILE" 2>/dev/null)
        if [ -n "$HOOK_EXPECTED_MD5" ]; then
            if ! stage_verified_file "$SOURCE_HOOK" "$HOOK_RAM" "$HOOK_EXPECTED_MD5" 755; then
                log "FAILED: DirectFB hook staging or hash check failed."
                return 1
            fi
            log "DirectFB hook payload: bytes=$(file_size "$HOOK_RAM") md5=$HOOK_EXPECTED_MD5 expected=$HOOK_EXPECTED_MD5"
        else
            HOOK_SOURCE_MD5=$(file_md5 "$SOURCE_HOOK")
            log "DirectFB hook payload: bytes=$(file_size "$SOURCE_HOOK") md5=$HOOK_SOURCE_MD5 expected="
            if ! stage_verified_file "$SOURCE_HOOK" "$HOOK_RAM" "$HOOK_SOURCE_MD5" 755; then
                log "FAILED: Could not stage DirectFB hook in volatile RAM."
                return 1
            fi
        fi
        log "SUCCESS: VJ.Tools filmstrip receiver staged in volatile RAM."
    fi

    if [ -f "$SOURCE_MODS" ]; then
        MODS_EXPECTED=$(awk 'NR == 1 {print $1}' "$PAYLOAD_ROOT/tools/libxz-mods.so.md5" 2>/dev/null)
        [ -n "$MODS_EXPECTED" ] || return 1
        MODS_MODE=$(cat "$PAYLOAD_ROOT/mods-mode" 2>/dev/null)
        case "$MODS_MODE" in observer|experimental) ;; *) return 1;; esac
        [ -f "$HOOK_RAM" ] || return 1
        stage_verified_file "$SOURCE_MODS" "$MODS_RAM" "$MODS_EXPECTED" 755 || return 1
        printf 'MODS_MODE=%s\nMODS_EXPECTED=%s\n' "$MODS_MODE" "$MODS_EXPECTED" > "$STAGE_STATE/mods.env" || return 1
        log "Standalone runtime staged in RAM: mode=$MODS_MODE md5=$MODS_EXPECTED"
        # Stage lightweight OTA tools before the OTA gate; heavy on-demand games/tools stay deferred.
        for OTA_FILE in xz-updater xz-runtime-smoke; do
            OTA_SOURCE="$PAYLOAD_ROOT/tools/$OTA_FILE"
            if [ -f "$OTA_SOURCE" ]; then
                OTA_EXPECTED=$(awk 'NR == 1 {print $1}' "$OTA_SOURCE.md5" 2>/dev/null)
                stage_verified_file "$OTA_SOURCE" "/dev/shm/$OTA_FILE" "$OTA_EXPECTED" 700 || return 1
                log "DOOM_USB_STAGED: $OTA_FILE md5=$OTA_EXPECTED"
            fi
        done
    fi
    : > "$STAGE_STATE/libs.ok"
    return 0
}

stage_core_helpers() {
    stage_auto_bridge || { log "AUTO_BRIDGE: RAM staging failed; native runtime untouched."; return 1; }
    stage_network_tools || return 1
    stage_djlink_helper
    stage_link_helper
    stage_livestems_helper
    : > "$STAGE_STATE/helpers.ok"
    return 0
}

apply_branding_pack() { # <branding_dir> <pack_file>
    abp_dir="$1"
    abp_pack="$2"
    abp_script="$abp_dir/apply.sh"
    if [ -e "$GUI_TARGET" ] && same_inode "$abp_pack" "$GUI_TARGET"; then
        log "FAILED: Refusing to patch GUI_TARGET directly; branding operates strictly in RAM."
        return 1
    fi
    if ! (cd "$abp_dir" && md5sum -c MD5SUMS) >>"$LOG" 2>&1; then
        return 1
    fi
    # Fast-path legacy 8-byte dd apply.sh (192k+ syscalls) with bit-identical 64 KiB block-aligned dd.
    if [ -f "$abp_dir/splash.rgb565" ] && [ -f "$abp_dir/logo.rgb565" ] &&
       grep -qF 'bs=8 seek=1541365' "$abp_script" 2>/dev/null &&
       grep -qF 'bs=8 seek=1779173' "$abp_script" 2>/dev/null &&
       grep -qF '1160eaec6cbb0e6e13ea22232a4b2edf' "$abp_script" 2>/dev/null; then
        abp_tmp="$abp_pack.patch.$$"
        if [ "$(file_size "$abp_pack")" = 17666908 ] &&
           [ "$(dd if="$abp_pack" bs=69608 count=1 2>/dev/null | md5sum | cut -d ' ' -f 1)" = 1160eaec6cbb0e6e13ea22232a4b2edf ] &&
           [ "$(file_size "$abp_dir/splash.rgb565")" = 768000 ] &&
           [ "$(file_size "$abp_dir/logo.rgb565")" = 103040 ]; then
            abp_ok=1
            # splash.rgb565: offset 12330920 = 188 * 65536 + 10152
            dd if="$abp_pack" of="$abp_tmp.blk" bs=65536 skip=188 count=1 2>/dev/null &&
            dd if="$abp_tmp.blk" of="$abp_tmp" bs=10152 count=1 2>/dev/null &&
            cat "$abp_dir/splash.rgb565" >> "$abp_tmp" &&
            [ "$(file_size "$abp_tmp")" = 778152 ] &&
            dd if="$abp_tmp" of="$abp_pack" bs=65536 seek=188 conv=notrunc 2>/dev/null || abp_ok=0
            if [ "$abp_ok" = 1 ]; then
                # logo.rgb565: offset 14233384 = 217 * 65536 + 12072
                dd if="$abp_pack" of="$abp_tmp.blk" bs=65536 skip=217 count=1 2>/dev/null &&
                dd if="$abp_tmp.blk" of="$abp_tmp" bs=12072 count=1 2>/dev/null &&
                cat "$abp_dir/logo.rgb565" >> "$abp_tmp" &&
                [ "$(file_size "$abp_tmp")" = 115112 ] &&
                dd if="$abp_tmp" of="$abp_pack" bs=65536 seek=217 conv=notrunc 2>/dev/null || abp_ok=0
            fi
            rm -f "$abp_tmp" "$abp_tmp.blk"
            if [ "$abp_ok" = 1 ] && [ "$(file_size "$abp_pack")" = 17666908 ]; then
                return 0
            fi
            return 1
        fi
        rm -f "$abp_tmp" "$abp_tmp.blk"
        return 1
    fi
    sh "$abp_script" "$abp_pack" >>"$LOG" 2>&1
}

stage_gui_pack() {
    GUI_FROM_TARGET=0
    GUI_HAD_BIND=0
    GUI_PRE_UNMOUNTED=0
    BRANDING_SUMS_MD5=""
    restore_prev_gui_bind() {
        if [ "$GUI_PRE_UNMOUNTED" = 1 ] && [ -f "$GUI_RAM" ]; then
            mount --bind "$GUI_RAM" "$GUI_TARGET" 2>/dev/null
        fi
    }
    if [ ! -f "$SOURCE_GUI" ]; then
        if [ ! -f "$PAYLOAD_ROOT/branding/apply.sh" ]; then
            log "No custom GUI pack in this payload."
            : > "$STAGE_STATE/gui.ok"
            return 0
        fi
        WAIT_MAX=$(ticks_for_seconds 45)
        WAIT_COUNT=0
        while [ ! -f "$GUI_TARGET" ] && [ "$WAIT_COUNT" -lt "$WAIT_MAX" ]; do
            nap_200ms
            WAIT_COUNT=$((WAIT_COUNT + 1))
        done
        [ -f "$GUI_TARGET" ] || return 1
        SOURCE_GUI="$GUI_TARGET"
        GUI_FROM_TARGET=1
        # If the exact verified branding pack is already bound in RAM, skip re-copying and re-patching 17.7 MB.
        if [ ! -f "$SOURCE_GUI_IP_PATCH" ] && [ -f "$PAYLOAD_ROOT/branding/MD5SUMS" ]; then
            BRANDING_SUMS_MD5=$(file_md5 "$PAYLOAD_ROOT/branding/MD5SUMS")
            if [ -n "$BRANDING_SUMS_MD5" ] && [ -f "$GUI_BRAND_STAMP" ] &&
               [ "$(head -n 1 "$GUI_BRAND_STAMP" 2>/dev/null)" = "$BRANDING_SUMS_MD5" ] &&
               [ -s "$GUI_RAM" ] && same_inode "$GUI_TARGET" "$GUI_RAM" &&
               (cd "$PAYLOAD_ROOT/branding" && md5sum -c MD5SUMS) >>"$LOG" 2>&1; then
                log "XZ_MODS_BRANDING: unchanged branding already active in RAM; skipping re-copy and patch."
                log "GUI_RUNTIME_PROOF: target=$GUI_TARGET md5=inode-verified expected=inode-verified"
                : > "$STAGE_STATE/gui.ok"
                return 0
            fi
        fi
        # Unmount any stale previous RAM bind before reading GUI_TARGET so we always copy pristine stock UBIFS data.
        if mount | grep -F " on $GUI_TARGET " >/dev/null 2>&1; then
            GUI_HAD_BIND=1
            if umount "$GUI_TARGET" 2>>"$LOG"; then
                GUI_PRE_UNMOUNTED=1
            else
                return 1
            fi
        fi
    fi

    GUI_EXPECTED_MD5=$(awk 'NR == 1 {print $1}' "$EXPECTED_GUI_MD5_FILE" 2>/dev/null)
    rm -f "$GUI_STAGE"
    if ! cp "$SOURCE_GUI" "$GUI_STAGE" 2>>"$LOG"; then
        log "FAILED: Could not stage custom GUI in /dev/shm."
        rm -f "$GUI_STAGE"
        restore_prev_gui_bind
        return 1
    fi

    GUI_BYTES=$(file_size "$GUI_STAGE")
    GUI_RUNTIME_MD5=""
    if [ -n "$GUI_EXPECTED_MD5" ]; then
        GUI_STAGE_MD5=$(file_md5 "$GUI_STAGE")
        log "GUI payload: bytes=$GUI_BYTES md5=$GUI_STAGE_MD5 expected=$GUI_EXPECTED_MD5"
        if [ "$GUI_STAGE_MD5" != "$GUI_EXPECTED_MD5" ]; then
            log "FAILED: Staged GUI hash does not match its manifest."
            rm -f "$GUI_STAGE"
            restore_prev_gui_bind
            return 1
        fi
        GUI_RUNTIME_MD5="$GUI_STAGE_MD5"
    elif [ "$GUI_FROM_TARGET" = 1 ] && [ -f "$PAYLOAD_ROOT/branding/apply.sh" ]; then
        # Branding mode reads stock imagedata.dat once from UBIFS; apply.sh checks exact size + header MD5,
        # and GUI_RUNTIME_PROOF verifies the bind mount inode below without duplicate 17.7 MB MD5 passes.
        GUI_SRC_BYTES=$(file_size "$SOURCE_GUI")
        if [ -z "$GUI_BYTES" ] || [ "$GUI_BYTES" != "$GUI_SRC_BYTES" ]; then
            log "FAILED: Staged GUI size mismatch ($GUI_BYTES != $GUI_SRC_BYTES)."
            rm -f "$GUI_STAGE"
            restore_prev_gui_bind
            return 1
        fi
        log "GUI payload: bytes=$GUI_BYTES source=$SOURCE_GUI (single-pass branding copy)"
    else
        GUI_SOURCE_MD5=$(file_md5 "$SOURCE_GUI")
        log "GUI payload: bytes=$GUI_BYTES md5=$GUI_SOURCE_MD5 expected="
        if [ "$(file_md5 "$GUI_STAGE")" != "$GUI_SOURCE_MD5" ]; then
            log "FAILED: Staged GUI hash mismatch."
            rm -f "$GUI_STAGE"
            restore_prev_gui_bind
            return 1
        fi
        GUI_RUNTIME_MD5="$GUI_SOURCE_MD5"
    fi

    if [ -f "$SOURCE_GUI_IP_PATCH" ]; then
        PATCH_EXPECTED_MD5=$(awk 'NR == 1 {print $1}' "$EXPECTED_GUI_IP_PATCH_MD5_FILE" 2>/dev/null)
        if [ -n "$PATCH_EXPECTED_MD5" ]; then
            if ! stage_verified_file "$SOURCE_GUI_IP_PATCH" "$GUI_IP_PATCH_RAM" "$PATCH_EXPECTED_MD5" 755; then
                log "FAILED: GUI IP patcher hash mismatch."
                rm -f "$GUI_STAGE"
                restore_prev_gui_bind
                return 1
            fi
        else
            rm -f "$GUI_IP_PATCH_RAM.next"
            if ! cp "$SOURCE_GUI_IP_PATCH" "$GUI_IP_PATCH_RAM.next" 2>>"$LOG" ||
               ! chmod 755 "$GUI_IP_PATCH_RAM.next" ||
               ! mv -f "$GUI_IP_PATCH_RAM.next" "$GUI_IP_PATCH_RAM"; then
                rm -f "$GUI_IP_PATCH_RAM.next" "$GUI_STAGE"
                restore_prev_gui_bind
                return 1
            fi
        fi
        DEVICE_IP=$(ifconfig eth0 2>/dev/null | sed -n 's/.*inet addr:\([0-9.]*\).*/\1/p' | head -n 1)
        [ -n "$DEVICE_IP" ] || DEVICE_IP="NO-IP"
        if ! "$GUI_IP_PATCH_RAM" "$GUI_STAGE" "$DEVICE_IP" >>"$LOG" 2>&1; then
            log "FAILED: Could not render runtime IP into GUI pack."
            rm -f "$GUI_STAGE"
            restore_prev_gui_bind
            return 1
        fi
        GUI_RUNTIME_MD5=$(file_md5 "$GUI_STAGE")
        log "GUI_IP_RUNTIME_PROOF: address=$DEVICE_IP md5=$GUI_RUNTIME_MD5"
    fi

    if [ -f "$PAYLOAD_ROOT/branding/apply.sh" ]; then
        if ! apply_branding_pack "$PAYLOAD_ROOT/branding" "$GUI_STAGE"; then
            rm -f "$GUI_STAGE"
            restore_prev_gui_bind
            return 1
        fi
        # In-place branding changes pixel payloads; bind proof uses same_inode (or hashes once if not bind-mounted).
        GUI_RUNTIME_MD5=""
        log "XZ_MODS_BRANDING: applied original loading artwork in RAM."
    fi

    # On an early USB mount apl_start may still be mounting the UBIFS GUI
    # partition. Wait for that target, then overlay only this file from RAM.
    WAIT_MAX=$(ticks_for_seconds 45)
    WAIT_COUNT=0
    while [ ! -f "$GUI_TARGET" ] && [ "$WAIT_COUNT" -lt "$WAIT_MAX" ]; do
        nap_200ms
        WAIT_COUNT=$((WAIT_COUNT + 1))
    done
    if [ ! -f "$GUI_TARGET" ]; then
        log "FAILED: GUI target did not appear after 45s."
        rm -f "$GUI_STAGE"
        restore_prev_gui_bind
        return 1
    fi

    if ! mv -f "$GUI_STAGE" "$GUI_RAM" 2>>"$LOG"; then
        log "FAILED: Could not publish staged RAM GUI."
        rm -f "$GUI_STAGE"
        restore_prev_gui_bind
        return 1
    fi
    if mount | grep -F " on $GUI_TARGET " >/dev/null 2>&1; then
        GUI_HAD_BIND=1
        if ! umount "$GUI_TARGET" 2>>"$LOG"; then
            rm -f "$GUI_BRAND_STAMP"
            return 1
        fi
    fi
    if ! mount --bind "$GUI_RAM" "$GUI_TARGET" 2>>"$LOG"; then
        log "FAILED: RAM GUI bind mount failed."
        rm -f "$GUI_BRAND_STAMP"
        return 1
    fi
    [ "$GUI_HAD_BIND" = 0 ] && : > "$STAGE_STATE/gui.fresh_bind"
    if same_inode "$GUI_TARGET" "$GUI_RAM" &&
       [ "$(file_size "$GUI_TARGET")" = "$(file_size "$GUI_RAM")" ]; then
        if [ -n "$GUI_RUNTIME_MD5" ]; then
            GUI_BOUND_MD5="$GUI_RUNTIME_MD5"
        else
            GUI_BOUND_MD5="inode-verified"
            GUI_RUNTIME_MD5="inode-verified"
        fi
    else
        [ -n "$GUI_RUNTIME_MD5" ] || GUI_RUNTIME_MD5=$(file_md5 "$GUI_RAM")
        GUI_BOUND_MD5=$(file_md5 "$GUI_TARGET")
    fi
    log "GUI_RUNTIME_PROOF: target=$GUI_TARGET md5=$GUI_BOUND_MD5 expected=$GUI_RUNTIME_MD5"
    if [ "$GUI_BOUND_MD5" != "$GUI_RUNTIME_MD5" ]; then
        log "FAILED: Bound GUI hash does not match the payload."
        if [ "$GUI_HAD_BIND" = 0 ]; then
            umount "$GUI_TARGET" 2>/dev/null
            rm -f "$STAGE_STATE/gui.fresh_bind" "$GUI_RAM" "$GUI_BRAND_STAMP"
        fi
        return 1
    fi
    if [ "$GUI_FROM_TARGET" = 1 ] && [ ! -f "$SOURCE_GUI_IP_PATCH" ] && [ -n "$BRANDING_SUMS_MD5" ]; then
        printf '%s\n' "$BRANDING_SUMS_MD5" > "$GUI_BRAND_STAMP" 2>/dev/null
    else
        rm -f "$GUI_BRAND_STAMP"
    fi
    log "SUCCESS: Custom GUI is bound from volatile RAM."
    : > "$STAGE_STATE/gui.ok"
    return 0
}

stage_deferred_assets() {
    # Games and on-demand utilities are separate programs staged from this USB boot image into RAM
    # after rbp has launched (before cleanup_payload unmounts PAYLOAD_ROOT).
    # No engine/WAD download or computer connection occurs on the XZ.
    [ -f "$SOURCE_MODS" ] || return 0
    for GAME_FILE in xz-doom doom1.wad xz-pc-wave-receive xz-support; do
        if [ "${OTA_TRIAL:-0}" = 1 ] && [ "$GAME_FILE" = xz-doom ] && [ -x /dev/shm/xz-doom ]; then
            continue
        fi
        GAME_SOURCE="$PAYLOAD_ROOT/tools/$GAME_FILE"
        if [ -f "$GAME_SOURCE" ]; then
            GAME_EXPECTED=$(awk 'NR == 1 {print $1}' "$GAME_SOURCE.md5" 2>/dev/null)
            if [ -n "$GAME_EXPECTED" ] && stage_verified_file "$GAME_SOURCE" "/dev/shm/$GAME_FILE" "$GAME_EXPECTED" 700; then
                log "DOOM_USB_STAGED: $GAME_FILE md5=$GAME_EXPECTED"
            else
                log "FAILED: Deferred optional asset $GAME_FILE failed hash verification; not staged."
            fi
        fi
    done
    return 0
}

stage_optional_assets() {
    [ -n "$STAGE_STATE" ] || { STAGE_STATE="/dev/shm/xz-stage-$$"; mkdir -p "$STAGE_STATE" || return 1; }
    RBP_VERIFIED_INODE=""
    RBP_VERIFIED_MD5=""
    rm -f "$STAGE_STATE"/*.ok "$STAGE_STATE/gui.fresh_bind" "$STAGE_STATE/rbp.md5" "$STAGE_STATE/rbp.inode" "$STAGE_STATE/mods.env"
    # Stage boot-critical RAM assets in parallel across the 4 Cortex-A9 cores before installing anything.
    ( LOG="$STAGE_STATE/rbp.log"; stage_rbp_binary ) &
    PID_RBP=$!
    ( LOG="$STAGE_STATE/libs.log"; stage_core_libs ) &
    PID_LIBS=$!
    ( LOG="$STAGE_STATE/helpers.log"; stage_core_helpers ) &
    PID_HELPERS=$!
    ( LOG="$STAGE_STATE/gui.log"; stage_gui_pack ) &
    PID_GUI=$!
    BG_PIDS="$PID_RBP $PID_LIBS $PID_HELPERS $PID_GUI"

    # Collect U-Boot options and network state concurrently with RAM staging.
    collect_rbp_options
    configure_vj_network

    STAGE_OK=1
    wait "$PID_RBP"     || STAGE_OK=0
    wait "$PID_LIBS"    || STAGE_OK=0
    wait "$PID_HELPERS" || STAGE_OK=0
    wait "$PID_GUI"     || STAGE_OK=0
    BG_PIDS=""
    flush_stage_logs

    if [ "$STAGE_OK" != 1 ] ||
       [ ! -f "$STAGE_STATE/rbp.ok" ] ||
       [ ! -f "$STAGE_STATE/libs.ok" ] ||
       [ ! -f "$STAGE_STATE/helpers.ok" ] ||
       [ ! -f "$STAGE_STATE/gui.ok" ]; then
        if [ -f "$STAGE_STATE/gui.fresh_bind" ]; then
            umount "$GUI_TARGET" 2>/dev/null
            rm -f "$GUI_RAM" "$GUI_BRAND_STAMP"
        fi
        if [ ! -f "$APPLIED_FLAG" ]; then
            rm -f "$HOOK_RAM" "$MODS_RAM" "$FB_TOOL_RAM" "$GUI_IP_PATCH_RAM"
        fi
        rm -f "$RBP_NEXT" "$RBP_WRAP_NEXT" "$GUI_STAGE" "$GUI_STAGE".patch.*
        return 1
    fi

    SOURCE_MD5=$(head -n 1 "$STAGE_STATE/rbp.md5" 2>/dev/null)
    RBP_VERIFIED_INODE=$(head -n 1 "$STAGE_STATE/rbp.inode" 2>/dev/null)
    RBP_VERIFIED_MD5="$SOURCE_MD5"
    [ -n "$SOURCE_MD5" ] || { rm -f "$RBP_NEXT"; return 1; }
    if [ -f "$STAGE_STATE/mods.env" ]; then
        MODS_MODE=$(sed -n 's/^MODS_MODE=//p' "$STAGE_STATE/mods.env" 2>/dev/null | head -n 1)
        MODS_EXPECTED=$(sed -n 's/^MODS_EXPECTED=//p' "$STAGE_STATE/mods.env" 2>/dev/null | head -n 1)
    fi
    return 0
}

log "=== XDJ-XZ Diagnostic Native Loader v3 (firmware 1.26) ==="
log "USB Mount Path: $USB"
trap cleanup_payload 0
trap 'exit 1' 1 2 15
if ! pin_own_payload; then
    log "FAILED: Could not pin this USB image; DJ process untouched."
    exit 1
fi
acquire_loader_lock || exit 1
# Test images carry their build number (owner rule 2026-11-25: "0.6.1 rNN"); release images have no such member.
[ -f "$PAYLOAD_ROOT/build-label" ] && log "BUILD: $(head -c 40 "$PAYLOAD_ROOT/build-label" | tr -cd 'A-Za-z0-9 .+-')"

if [ -f "$APPLIED_FLAG" ]; then
    CURRENT_PID=$(live_player_pid 2>/dev/null)
    REQUESTED_RBP=$(awk 'NR == 1 {print $1}' "$EXPECTED_MD5_FILE" 2>/dev/null)
    REQUESTED_MODS=$(awk 'NR == 1 {print $1}' "$PAYLOAD_ROOT/tools/libxz-mods.so.md5" 2>/dev/null)
    REQUESTED_MODE=$(cat "$PAYLOAD_ROOT/mods-mode" 2>/dev/null)
    if [ -n "$CURRENT_PID" ] && [ -n "$REQUESTED_MODS" ] &&
       tr '\000' '\n' < "/proc/$CURRENT_PID/environ" 2>/dev/null | grep -qxF "XZ_MODS_BOOT_RUNTIME=$REQUESTED_MODS:$REQUESTED_MODE"; then
        log "Exact runtime already applied this boot: $REQUESTED_MODS"
        MODS_MODE="$REQUESTED_MODE"
        usb_coldplug_start "$CURRENT_PID"
        verify_running_rbp "$CURRENT_PID" "$(cat "$APPLIED_FLAG" 2>/dev/null)"
        sync
        exit 0
    fi
    if [ -z "$CURRENT_PID" ] && [ -n "$REQUESTED_RBP" ] && [ -f "$APPLIED_RUNTIME_STAMP" ] &&
       [ "$(head -n 1 "$APPLIED_RUNTIME_STAMP" 2>/dev/null)" = "$REQUESTED_RBP:$REQUESTED_MODS:$REQUESTED_MODE" ] &&
       { [ -x "$RBP_REAL" ] || [ -x "$RBP" ]; } &&
       { [ ! -f "$SOURCE_HOOK" ] || [ -f "$HOOK_RAM" ]; } &&
       { [ -z "$REQUESTED_MODS" ] || [ -f "$MODS_RAM" ]; }; then
        log "Exact runtime already staged for early boot: ${REQUESTED_MODS:-$REQUESTED_RBP}"
        sync
        exit 0
    fi
fi

if live_insert_should_defer "$PAYLOAD_ROOT" "$APPLIED_FLAG"; then
    sync
    exit 0
fi
[ -f "$APPLIED_FLAG" ] && log "A different runtime was applied earlier; updating to this payload."

if [ ! -f "$SOURCE_RBP" ]; then
    log "FAILED: $SOURCE_RBP is missing from the mounted payload."
    rm -f "$APPLYING_FLAG"
    sync
    exit 1
fi

STAGE_STATE="/dev/shm/xz-stage-$$"
if ! mkdir -p "$STAGE_STATE" 2>>"$LOG"; then
    log "FAILED: Could not create volatile RAM staging state directory."
    rm -f "$APPLYING_FLAG"
    sync
    exit 1
fi

start_telnet

# Stage rbp, libraries, helpers, and GUI pack in RAM. A stock player still booting is stopped first; any other
# player is left alone until staging is verified.
stop_stock_player_early
if ! stage_optional_assets; then
    rm -f "$RBP_NEXT" "$APPLYING_FLAG"
    sync
    exit 1
fi

OTA_TRIAL=0
if false; then # XZ Mods: selected version is pinned; skip OTA apply
    if LD_PRELOAD= /dev/shm/xz-updater apply "$USB" >>"$LOG" 2>&1; then
        OTA_TRIAL=1
        RBP_VERIFIED_INODE=""
        RBP_VERIFIED_MD5=""
        log "OTA_TRIAL_READY: verified libraries staged; checking the DJ process before acceptance."
    else
        log "OTA_BASE_OR_RECOVERY: continuing with the USB runtime."
    fi
fi

finish_ota_trial() {
    trial_pid="$1"
    if [ "$OTA_TRIAL" = 1 ]; then
        if verify_running_rbp "$trial_pid" "$SOURCE_MD5" &&
           LD_PRELOAD= /dev/shm/xz-updater accept "$USB" "$trial_pid" >>"$LOG" 2>&1; then
            log "OTA_ACCEPTED: new process, mappings, and RAM hashes verified."
        else
            log "OTA_ROLLBACK: trial failed; restoring the original USB runtime."
            LD_PRELOAD= /dev/shm/xz-updater reject "$USB" >>"$LOG" 2>&1
            [ -n "$trial_pid" ] && kill "$trial_pid" 2>/dev/null
            ota_max=$(ticks_for_seconds 5)
            ota_wait=0
            while kill -0 "$trial_pid" 2>/dev/null && [ "$ota_wait" -lt "$ota_max" ]; do nap_200ms; ota_wait=$((ota_wait+1)); done
            if kill -0 "$trial_pid" 2>/dev/null; then kill -KILL "$trial_pid" 2>/dev/null; fi
            launch_runtime_rbp
            wait_for_rbp_ready "$RBP_LAUNCH_PID" 5
            configure_vj_network
        fi
    fi
}

OLD_PID=$(live_player_pid 2>/dev/null)
if [ -n "$OLD_PID" ] && [ "$OTA_TRIAL" = 0 ] && [ -f "$APPLIED_FLAG" ] &&
   [ "$(cat "$APPLIED_FLAG" 2>/dev/null)" = "$SOURCE_MD5" ] &&
   { [ -z "$MODS_MODE" ] || tr '\000' '\n' < "/proc/$OLD_PID/environ" 2>/dev/null | grep -qxF "XZ_MODS_BOOT_RUNTIME=$MODS_EXPECTED:$MODS_MODE"; }; then
    wait_for_coldboot_wrapper_exec "$OLD_PID" /proc 3
    if rbp_is_hooked_and_verified "$OLD_PID"; then
        rm -f "$RBP_NEXT" "$RBP_WRAP_NEXT" "$APPLYING_FLAG"
        log "Exact runtime booted concurrently during staging (PID=$OLD_PID); skipping redundant restart."
        usb_coldplug_start "$OLD_PID"
        verify_running_rbp "$OLD_PID" "$SOURCE_MD5"
        sync
        exit 0
    fi
fi
if [ -z "$OLD_PID" ] && [ "$STOCK_STOPPED" = 0 ]; then
    # Cold boot before apl_start: install a self-replacing RAM-only wrapper when hooks are staged
    # so apl_start boots the first (and only) rbp directly with LD_PRELOAD, avoiding a mid-boot restart.
    if [ -f "$HOOK_RAM" ] && [ "$OTA_TRIAL" = 0 ] && install_rbp_coldboot_wrapper; then
        log "Installed rbp in tmpfs with cold-boot wrapper: md5=$SOURCE_MD5"
    else
        if ! mv -f "$RBP_NEXT" "$RBP" 2>>"$LOG"; then
            log "FAILED: Atomic rbp replacement failed."
            rm -f "$RBP_NEXT" "$RBP_WRAP_NEXT" "$APPLYING_FLAG"
            sync
            exit 1
        fi
        rm -f "$RBP_REAL" "$RBP_WRAP_NEXT"
        log "Installed rbp in tmpfs: md5=$SOURCE_MD5"
    fi

    EARLY_BOOT_GEN="$$"
    printf '%s\n' "$EARLY_BOOT_GEN" > "$EARLY_BOOT_GEN_FILE" 2>/dev/null
    echo "$SOURCE_MD5" > "$APPLIED_FLAG"
    printf '%s\n' "$SOURCE_MD5:${MODS_EXPECTED:-}:$MODS_MODE" > "$APPLIED_RUNTIME_STAMP" 2>/dev/null
    rm -f "$APPLYING_FLAG"
    log "Early boot: patched rbp installed before apl_start. A delayed verifier is armed."

    # Defer non-critical on-demand tools (xz-doom, doom1.wad, xz-support, etc.) to a detached
    # background worker that immediately unmounts PAYLOAD_ROOT once finished, so udev returns at once.
    if [ -f "$SOURCE_MODS" ]; then
        (
            cd /
            MAIN_LOG="$LOG"
            cleanup_deferred_payload() {
                LOG="$MAIN_LOG"
                if [ -f "$STAGE_STATE/deferred.log" ]; then
                    cat "$STAGE_STATE/deferred.log" >> "$MAIN_LOG" 2>/dev/null
                    rm -f "$STAGE_STATE/deferred.log"
                fi
                rm -rf "$STAGE_STATE" 2>/dev/null
                if [ "$PAYLOAD_MOUNTED" = 1 ]; then
                    umount -D "$PAYLOAD_ROOT" 2>>"$MAIN_LOG" || return
                    PAYLOAD_MOUNTED=0
                fi
                [ -z "$PAYLOAD_LOOP" ] || { losetup -d "$PAYLOAD_LOOP" 2>>"$MAIN_LOG"; PAYLOAD_LOOP=""; }
                rmdir "$PAYLOAD_ROOT" 2>/dev/null
            }
            trap cleanup_deferred_payload 0
            trap 'exit 1' 1 2 15
            LOG="$STAGE_STATE/deferred.log"
            stage_deferred_assets
            LOG="$MAIN_LOG"
        ) </dev/null >/dev/null 2>&1 &
        DEFERRED_BG_PID=$!
        [ -n "$DEFERRED_BG_PID" ] && PAYLOAD_HANDED_OFF=1
    fi

    (
        trap - 0
        cd /
        early_gen_current() {
            [ ! -f "$EARLY_BOOT_GEN_FILE" ] || [ "$(head -n 1 "$EARLY_BOOT_GEN_FILE" 2>/dev/null)" = "$EARLY_BOOT_GEN" ]
        }
        # Poll for apl_start to launch rbp instead of sleeping 25s unconditionally.
        eb_max=$(ticks_for_seconds 25)
        eb_wait=0
        while ! live_player && [ "$eb_wait" -lt "$eb_max" ]; do
            early_gen_current || exit 0
            nap_200ms
            eb_wait=$((eb_wait + 1))
        done
        early_gen_current || exit 0
        DELAYED_PID=$(live_player_pid 2>/dev/null)
        log "Delayed boot probe found rbp PID(s): $DELAYED_PID"
        if [ "$RBP_WRAPPER_INSTALLED" = 1 ] && [ -n "$DELAYED_PID" ]; then
            if wait_for_coldboot_wrapper_exec "$DELAYED_PID" /proc 3; then
                wait_for_rbp_ready "$DELAYED_PID" 5
            fi
        fi
        early_gen_current || exit 0
        if [ -n "$DELAYED_PID" ] && rbp_is_hooked_and_verified "$DELAYED_PID"; then
            if [ "$RBP_WRAPPER_INSTALLED" = 1 ]; then
                log "Early boot wrapper succeeded: rbp PID=$DELAYED_PID booted directly with RAM hooks (no restart needed)."
            fi
            configure_vj_network
        else
            if [ -f "$RBP_REAL" ]; then
                mv -f "$RBP_REAL" "$RBP" 2>>"$LOG"
            fi
            rm -f "$RBP_WRAP_NEXT"
            if [ -f "$HOOK_RAM" ] || [ -z "$DELAYED_PID" ]; then
                log "Restarting early-boot rbp once so the RAM-only DirectFB hook is loaded."
                [ -n "$DELAYED_PID" ] && killall -9 rbp 2>/dev/null
                if launch_runtime_rbp; then
                    DELAYED_PID="$RBP_LAUNCH_PID"
                    wait_for_rbp_ready "$DELAYED_PID" 5
                    configure_vj_network
                else
                    DELAYED_PID=""
                fi
            fi
        fi
        usb_coldplug_start "$DELAYED_PID"
        verify_running_rbp "$DELAYED_PID" "$SOURCE_MD5"
        finish_ota_trial "$DELAYED_PID"
        usb_gadget_snapshot
        network_snapshot
        sync
    ) </dev/null >/dev/null 2>&1 &
    # Detached stdio (everything above logs to $LOG): the boot stick's udev RUN chain must end when this script
    # exits, not 35 s later with this verifier, or the other USB slot's chain (mount and notice) waits behind it
    # and lands after the player restart (GitHub #6, USB 2 at boot).

    sync
    exit 0
fi

# Invalidate any earlier early-boot delayed verifier before replacing a live player.
printf '%s\n' "$$" > "$EARLY_BOOT_GEN_FILE" 2>/dev/null

# Atomically rename the hash-verified new inode over the live executable. This
# avoids ETXTBSY behavior when replacing a currently mapped ELF; verify_running_rbp
# verifies /proc/$PID/exe matches this inode (or re-hashes on fallback) for RUNTIME_PROOF.
if ! mv -f "$RBP_NEXT" "$RBP" 2>>"$LOG"; then
    log "FAILED: Atomic rbp replacement failed."
    rm -f "$RBP_NEXT" "$RBP_WRAP_NEXT" "$APPLYING_FLAG"
    sync
    exit 1
fi
rm -f "$RBP_REAL" "$RBP_WRAP_NEXT"
log "Installed rbp in tmpfs: md5=$SOURCE_MD5"

if [ -n "$OLD_PID" ]; then
    log "Live insertion: replacing running rbp PID(s) $OLD_PID."
    killall -9 rbp 2>/dev/null
else
    log "Boot window: starting the patched rbp in place of the stock player."
fi

if ! launch_runtime_rbp; then
    log "FAILED: Could not launch patched rbp."
    rm -f "$APPLYING_FLAG"
    sync
    exit 1
fi
NEW_PID="$RBP_LAUNCH_PID"

# Stage optional tools and read-only diagnostics while hooked rbp starts; join before unmounting PAYLOAD_ROOT.
( LOG="$STAGE_STATE/deferred.log"; stage_deferred_assets ) &
PID_DEFERRED=$!
( LOG="$STAGE_STATE/diag.log"; usb_gadget_snapshot; network_snapshot ) &
PID_DIAG=$!
BG_PIDS="$PID_DEFERRED $PID_DIAG"

wait_for_rbp_ready "$NEW_PID" 5
configure_vj_network
if verify_running_rbp "$NEW_PID" "$SOURCE_MD5"; then
    finish_ota_trial "$NEW_PID"
    echo "$SOURCE_MD5" > "$APPLIED_FLAG"
    printf '%s\n' "$SOURCE_MD5:${MODS_EXPECTED:-}:$MODS_MODE" > "$APPLIED_RUNTIME_STAMP" 2>/dev/null
    STATUS=0
else
    rm -f "$APPLIED_RUNTIME_STAMP"
    STATUS=1
fi
rm -f "$APPLYING_FLAG"

wait "$PID_DEFERRED" 2>/dev/null
wait "$PID_DIAG" 2>/dev/null
BG_PIDS=""
flush_stage_logs

log "=== XDJ-XZ Diagnostic Native Loader Complete (status $STATUS) ==="
sync
exit "$STATUS"
