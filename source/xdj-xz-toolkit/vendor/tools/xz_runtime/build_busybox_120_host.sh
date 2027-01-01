#!/bin/bash
# Host build of busybox 1.20.2 - the version the XDJ-XZ 1.26 runs its loader with - for the loader's host tests.
# Two defects reached the unit because the tests ran only on bash, dash and busybox 1.36:
#   - busybox 1.20 grep -x without -F matched nothing (coldplug skipped every replay);
#   - its pidof lists zombies (a killed player looked alive to the registry stop).
# Usage (Linux, as root): sh build_busybox_120_host.sh [dir]   (default /root/bb120; prints the applet directory)
# Then: XZ_BUSYBOX_120_DIR=<dir>/bin sh test_edb_registry.sh
#       XZ_BUSYBOX_120_DIR=<dir>/bin python3 tools/test_usb_coldplug.py
set -e
D=${1:-/root/bb120}
mkdir -p "$D" && cd "$D"
[ -f busybox-1.20.2.tar.bz2 ] || curl -fsSL -o busybox-1.20.2.tar.bz2 https://busybox.net/downloads/busybox-1.20.2.tar.bz2
echo "eb13ff01dae5618ead2ef6f92ba879e9e0390f9583bd545d8789d27cf39b6882  busybox-1.20.2.tar.bz2" | sha256sum -c - >/dev/null
[ -d busybox-1.20.2 ] || tar xjf busybox-1.20.2.tar.bz2
cd busybox-1.20.2
make allnoconfig >/dev/null 2>&1
for o in ASH ASH_BASH_COMPAT ASH_JOB_CONTROL ASH_ECHO ASH_PRINTF ASH_TEST ASH_GETOPTS ASH_CMDCMD ASH_ALIAS \
         FEATURE_SH_IS_ASH SH_MATH_SUPPORT SH_MATH_SUPPORT_64 FEATURE_SH_NOFORK \
         GREP FEATURE_GREP_EGREP_ALIAS SED AWK LS FEATURE_LS_FILETYPES FEATURE_LS_FOLLOWLINKS SORT CAT TR MKDIR RMDIR \
         SLEEP FEATURE_FANCY_SLEEP FEATURE_FLOAT_SLEEP PRINTF CUT HEAD FEATURE_FANCY_HEAD KILL KILLALL PIDOF ECHO TEST RM TIMEOUT DD FEATURE_DD_IBS_OBS MD5SUM FEATURE_MD5_SHA1_SUM_CHECK TOUCH \
         EXPR WC TAIL MV CP CHMOD LN READLINK ENV TRUE FALSE BASENAME DIRNAME; do
    sed -i "s/^# CONFIG_$o is not set/CONFIG_$o=y/" .config
done
# 2012 source, current glibc: rlimit types are no longer pulled in implicitly.
sed -i 's|^CONFIG_EXTRA_CFLAGS=.*|CONFIG_EXTRA_CFLAGS="-include sys/resource.h"|' .config
yes "" | make oldconfig >/dev/null 2>&1 || true
make -j8 busybox > "$D/build.log" 2>&1 || { tail -20 "$D/build.log"; exit 1; }
cp busybox "$D/busybox-1.20.2-host"
mkdir -p "$D/bin"
for a in sh ash grep sed awk ls sort cat tr mkdir rmdir sleep printf cut head kill killall pidof echo test [ rm \
         timeout dd md5sum touch expr wc tail mv cp chmod ln readlink env true false basename dirname; do
    ln -sf "$D/busybox-1.20.2-host" "$D/bin/$a"
done
printf 'sdb1\n' > "$D/grep-check"
if "$D/bin/grep" -qx sdb1 "$D/grep-check"; then echo "note: grep -x matched (not the unit's behaviour)"; fi
echo "$D/bin"
