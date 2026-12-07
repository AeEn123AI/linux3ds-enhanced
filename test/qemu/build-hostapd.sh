#!/bin/bash
# Cross-build a test-only hostapd (hostap 2.12, same version as the
# wpa_supplicant in the initramfs) for the QEMU success-path test. Built in a
# scratch copy; never part of the 3DS initramfs.
set -euo pipefail
. "$(dirname "$0")/../../scripts/env.sh"
BOUT="$OUT/buildroot"
CC="$BOUT/host/bin/arm-linux-gcc"
SYSROOT=$(ls -d "$BOUT"/host/*/sysroot | head -n1)
VER=2.12
SHA256=f43502561c28ba47ab77e18e1a973d07361c68cc8b14178e619bd5796b70eabd
TARBALL="$SRC/dl-hostapd/hostapd-$VER.tar.gz"
[ -f "$TARBALL" ] || { mkdir -p "$SRC/dl-hostapd"; curl -sSfL -o "$TARBALL" "https://w1.fi/releases/hostapd-$VER.tar.gz"; }
echo "$SHA256  $TARBALL" | sha256sum -c --quiet || { echo "hostapd tarball checksum mismatch" >&2; exit 1; }
W="$OUT/hostapd-test"
rm -rf "$W"; mkdir -p "$W/src"; tar xzf "$TARBALL" -C "$W/src" --strip-components=1
cat > "$W/src/hostapd/.config" <<CFG
CONFIG_DRIVER_NL80211=y
CONFIG_LIBNL32=y
CONFIG_TLS=internal
CONFIG_INTERNAL_LIBTOMMATH=y
CONFIG_NO_RANDOM_POOL=y
CONFIG_CTRL_IFACE=y
CFG
make -C "$W/src/hostapd" -j"$JOBS" CC="$CC" \
	EXTRA_CFLAGS="--sysroot=$SYSROOT -I$SYSROOT/usr/include/libnl3" \
	LDFLAGS="--sysroot=$SYSROOT" PKG_CONFIG=false hostapd >/dev/null
cp "$W/src/hostapd/hostapd" "$W/hostapd"
"$BOUT/host/bin/arm-linux-strip" "$W/hostapd"
file "$W/hostapd"
