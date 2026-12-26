# SPDX-License-Identifier: MPL-2.0
# Load XZ Mods into the player that is already running, without restarting it (docs/live-attach.md).
#
# orchestrator.sh reads this file from the boot image, and only after live_insert_should_defer decided that the
# running player must not be restarted. It uses that script's functions and variables and never kills, replaces or
# restarts rbp: whatever fails here leaves the stock player as it was until the next power-on.
#
# live-insert in the image: attach      = everything but the audio path now, the audio path when both decks stop
#                           attach-full = the audio path too while tracks play
#
# Two files on the stick turn it off, whatever the image says:
#   XZ_NO_ATTACH                        made by the owner
#   XZ_RUNTIME/live-attach-unfinished   left when an earlier attach did not finish (crash, power cut, stick pulled).
#                                       Empty: this script's. With text in it: made by the runtime around the audio
#                                       path (mods/attach_runtime.c), which also removes it.

LA_ATTACHER_RAM="/dev/shm/xz-attach/xz-attach"

live_attach_already() { # <pid>: some XZ Mods library is mapped, preloaded or attached, this version or another
    grep -q 'libxz-mods\|libxz-directfb-hook' "/proc/$1/maps" 2>/dev/null
}

live_attach_report() { # what was armed and for how long the cores were held: the stick is all most people can read
    grep 'LIVE_ATTACH: ' /dev/shm/xz-mods.log >>"$LOG" 2>/dev/null
    cat "${LA_ATTACHER_RAM%/*}/state" >>"$LOG" 2>/dev/null
}

# What the runtime in player <pid> last wrote: words armed, words it can arm now and has not (at the staged level
# those of the audio path wait for the decks), audio words not armed, seconds at work, sleeps of the audio thread.
live_attach_state() {
    awk -F'[ =]' -v pid="$1" '
        $1 == "audio" {audio = $5 + 0}
        $1 == "total" {armed = $3 + 0; waits = $5 + 0; if ($9 == "staged") waits -= audio}
        $1 == "alive" && $3 == pid {print armed + 0, waits + 0, audio + 0, $5 + 0, $7 + 0}
    ' "${LA_ATTACHER_RAM%/*}/state" 2>/dev/null
}

live_attach_follow() { # 0: all is armed and the player worked on for a while; 1: not armed in time; 2: no sign of life
    la_left="${XZ_LIVE_ATTACH_LIMIT:-180}"
    while :; do
        set -- $(live_attach_state "$la_pid")
        la_armed="${1:-0}"
        [ "$la_armed" -gt 0 ] && [ "$2" = 0 ] && break
        [ "$la_left" -gt 0 ] && live_player || return 1
        la_left=$((la_left - 1))
        sleep 1
    done
    la_seconds="$4"
    la_periods="$5"
    sleep "${XZ_LIVE_ATTACH_WATCH:-15}"
    set -- $(live_attach_state "$la_pid")
    la_armed="${1:-0}"
    [ "${4:-0}" -gt "$la_seconds" ] && [ "${5:-0}" -gt "$la_periods" ] || return 2
}

live_attach_unmark() { # the runtime's own mark is left to it
    [ -s "$la_unfinished" ] || rm -f "$la_unfinished"
}

live_attach_stage() {
    LA_SOURCE="$PAYLOAD_ROOT/tools/xz-attach"
    LA_EXPECTED=$(awk 'NR == 1 {print $1}' "$LA_SOURCE.md5" 2>/dev/null)
    [ -n "$LA_EXPECTED" ] && [ "$(file_md5 "$LA_SOURCE")" = "$LA_EXPECTED" ] || return 1
    LA_DIR="${LA_ATTACHER_RAM%/*}"
    [ ! -L "$LA_DIR" ] && mkdir -p "$LA_DIR" && [ "$(cd -P "$LA_DIR" && pwd -P)" = "$LA_DIR" ] || return 1
    rm -f "$LA_DIR/state"
    # The libraries and helpers are the cold start's. The picture pack is not: the player has it open already.
    XZ_LIVE_ATTACH=1
    stage_optional_assets || return 1
    [ -n "$MODS_MODE" ] && [ -f "$HOOK_RAM" ] && [ -f "$MODS_RAM" ] || return 1
    cp "$LA_SOURCE" "$LA_ATTACHER_RAM.next" && [ "$(file_md5 "$LA_ATTACHER_RAM.next")" = "$LA_EXPECTED" ] &&
        chmod 700 "$LA_ATTACHER_RAM.next" && mv -f "$LA_ATTACHER_RAM.next" "$LA_ATTACHER_RAM" || return 1
    MODS_OBSERVE=0
    MODS_UI=1
    [ "$MODS_MODE" = observer ] && MODS_OBSERVE=1 && MODS_UI=0
    # A running process keeps its environment: what launch_runtime_rbp exports goes through this file instead.
    cat > "$LA_DIR/settings" <<EOF
LEVEL=$1
XZ_MODS_ENABLE=1
XZ_MODS_OBSERVER=$MODS_OBSERVE
XZ_MODS_UI=$MODS_UI
XZ_MODS_STEMS=1
XZ_MODS_KEYSHIFT=$MODS_UI
XZ_MODS_NATIVE_VIEW=$MODS_UI
XZ_MODS_SHELL=$MODS_UI
XZ_MODS_SETTINGS_READONLY=1
XZ_MODS_BOOT_RUNTIME=$MODS_EXPECTED:$MODS_MODE
XZ_MODS_USB=$USB
XZ_MODS_DECK_INPUT_TRACE=1
XZ_MODS_ATTACH_NOTE=$la_unfinished
EOF
}

live_attach() {
    case "$(head -n 1 "$PAYLOAD_ROOT/live-insert" 2>/dev/null | tr -cd 'a-z-')" in
        attach) la_level=staged;;
        attach-full) la_level=full;;
        *) return 0;;
    esac
    la_unfinished="$OUT/live-attach-unfinished"
    la_pid=$(pidof rbp 2>/dev/null)
    case "$la_pid" in
        ''|*[!0-9]*) log "LIVE_ATTACH: refused, not exactly one player process ($la_pid)."; return 0;;
    esac
    if live_attach_already "$la_pid"; then
        live_attach_report
        set -- $(live_attach_state "$la_pid")
        # An earlier attach that got everything in is no reason to stay off. One that did not is.
        if [ "${1:-0}" -gt 0 ] && [ "$2" = 0 ]; then
            if [ "$3" = 0 ]; then rm -f "$la_unfinished"; else live_attach_unmark; fi
        fi
        log "LIVE_ATTACH: this player already has XZ Mods; nothing to do."
        [ ! -e "$la_unfinished" ] || log "LIVE_ATTACH: an earlier attach did not finish. Attach stays off for this USB: delete XZ_RUNTIME/live-attach-unfinished to allow it again."
        return 0
    fi
    if [ -e "$USB/XZ_NO_ATTACH" ]; then
        log "LIVE_ATTACH: off, XZ_NO_ATTACH is on this USB; XZ Mods starts at the next power-on."
        return 0
    fi
    if [ -e "$la_unfinished" ]; then
        log "LIVE_ATTACH: off, the last attach did not finish; XZ Mods starts at the next power-on. Delete XZ_RUNTIME/live-attach-unfinished to allow it again."
        return 0
    fi
    if ! live_attach_stage "$la_level"; then
        log "LIVE_ATTACH: refused, a file is missing or damaged; the player is untouched."
        return 0
    fi
    # In a subshell: busybox ends the whole script when the redirection of a special built-in fails.
    if ! ( : > "$la_unfinished" ) 2>/dev/null; then
        log "LIVE_ATTACH: refused, this USB cannot be written; the player is untouched."
        return 0
    fi
    sync
    log "LIVE_ATTACH: loading XZ Mods into the running player PID=$la_pid level=$la_level; DECK 3/4 and the loading picture need the next power-on."
    # In the background and off the image: the stick's udev chain and /mnt/iso must not wait for it.
    (
        cd /
        "$LA_ATTACHER_RAM" --pid "$la_pid" --receiver "$HOOK_RAM" --mods "$MODS_RAM" \
            --config "${LA_ATTACHER_RAM%/*}/settings" >>"$LOG" 2>&1
        la_status=$?
        la_follow=0
        if [ "$la_status" = 0 ]; then live_attach_follow || la_follow=$?; else sleep "${XZ_LIVE_ATTACH_WATCH:-15}"; fi
        live_attach_report
        if ! live_player; then
            ( : >> "$la_unfinished" ) 2>/dev/null
            log "LIVE_ATTACH: FAILED, the player stopped after the attach (status $la_status). Attach stays off for this USB."
        elif [ "$la_status" = 2 ]; then
            rm -f "$la_unfinished"
            log "LIVE_ATTACH: refused, the player is untouched; XZ Mods starts at the next power-on."
        elif [ "$la_status" != 0 ]; then
            log "LIVE_ATTACH: not loaded (status $la_status), the player is still there. Attach stays off for this USB."
        elif [ "$la_follow" = 1 ]; then
            log "LIVE_ATTACH: not finished after ${XZ_LIVE_ATTACH_LIMIT:-180} s, $la_armed words armed. Attach stays off for this USB."
        elif [ "$la_follow" = 2 ]; then
            ( : >> "$la_unfinished" ) 2>/dev/null
            log "LIVE_ATTACH: $la_armed words armed, but no sign of life from the player's audio after that. Attach stays off for this USB."
        else
            live_attach_unmark
            log "LIVE_ATTACH: done, $la_armed words armed; ${XZ_LIVE_ATTACH_WATCH:-15} s later the player's audio still runs."
        fi
        sync
    ) </dev/null >/dev/null 2>&1 &
}

live_attach
