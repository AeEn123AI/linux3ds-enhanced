#!/bin/bash
# Build the signed local Alpine armhf APK repository containing all 3DS
# hardware daemons, scripts, OpenRC services, desktop config, and our Linux
# kernel modules.
#
# Output: $APK_REPO_OUT (default $OUT/l3ds-repo):
#   linux3ds@local.rsa.pub
#   SHA256SUMS
#   armhf/APKINDEX.tar.gz
#   armhf/linux3ds-kernel-modules-<kver>-r0.apk
#   armhf/linux3ds-base-<ver>-r0.apk
#   armhf/linux3ds-osk-<ver>-r0.apk
#   armhf/linux3ds-desktop-<ver>-r0.apk
set -euo pipefail
. "$(dirname "$0")/env.sh"

MOD_DIR="${LINUX3DS_MODULES:-$OUT/modules}"
BR_OUT="${BR_OUT:-$OUT/buildroot}"
REPO_OUT="${APK_REPO_OUT:-$OUT/l3ds-repo}"
L3DS_VER="${L3DS_APK_VER:-0.4.2-r0}"
KREL_FILE="${KREL_FILE:-$KOUT/include/config/kernel.release}"

[ -d "$MOD_DIR/lib/modules" ] || { echo "build-apk-repo: missing $MOD_DIR/lib/modules" >&2; exit 1; }
[ -d "$BR_OUT/target" ]       || { echo "build-apk-repo: missing $BR_OUT/target (run build-rootfs.sh)" >&2; exit 1; }

if [ -f "$KREL_FILE" ]; then
	KREL=$(cat "$KREL_FILE")
else
	KREL=$(ls "$MOD_DIR/lib/modules" | head -n1)
fi
# Sanitize kernel release to valid Alpine pkgver (e.g. 7.3.7-00089-g... -> 7.3.7-r0)
KVER_NUM=$(echo "$KREL" | sed -n 's/^\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\).*/\1/p')
[ -n "$KVER_NUM" ] || KVER_NUM="7.3.7"
KMOD_VER="${KVER_NUM}-r0"

STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT

# 1. linux3ds-kernel-modules
P_KMOD="$STAGE/kmod"
mkdir -p "$P_KMOD/lib/modules"
cp -a "$MOD_DIR/lib/modules/." "$P_KMOD/lib/modules/"

# 2. linux3ds-base (WiFi helper, firmware extractor, l3ds-desktop, OpenRC services, bye/home)
P_BASE="$STAGE/base"
OV="$REPO/rootfs/br2-external/board/linux3ds/overlay"
mkdir -p "$P_BASE/usr/lib/linux3ds" "$P_BASE/usr/bin" "$P_BASE/usr/sbin" "$P_BASE/etc/init.d" "$P_BASE/etc/profile.d"
cp "$OV/usr/lib/linux3ds/common.sh" "$P_BASE/usr/lib/linux3ds/"
cp "$OV/usr/lib/linux3ds/redact"    "$P_BASE/usr/lib/linux3ds/"
cp "$OV/usr/share/udhcpc/default.script" "$P_BASE/usr/lib/linux3ds/udhcpc.script"
cp "$OV/usr/sbin/wifi"              "$P_BASE/usr/sbin/"
cp "$OV/usr/sbin/wifi-test"         "$P_BASE/usr/sbin/"
cp "$OV/usr/sbin/power-button"      "$P_BASE/usr/sbin/"
cp "$OV/usr/sbin/l3ds-clock"        "$P_BASE/usr/sbin/"
cp "$REPO/alpine/scripts/bye"       "$P_BASE/usr/sbin/"
cp "$REPO/alpine/scripts/home"      "$P_BASE/usr/sbin/"
cp "$REPO/alpine/scripts/l3ds-desktop" "$P_BASE/usr/bin/"
cp "$REPO/alpine/profile/l3ds-desktop-hint.sh" "$P_BASE/etc/profile.d/"
cp "$OV/etc/profile.d/l3ds-tz.sh"   "$P_BASE/etc/profile.d/"
if [ -x "$BR_OUT/target/usr/bin/ar6014-fwextract" ]; then
	cp "$BR_OUT/target/usr/bin/ar6014-fwextract" "$P_BASE/usr/bin/"
elif [ -x "$BR_OUT/target/usr/sbin/ar6014-fwextract" ]; then
	cp "$BR_OUT/target/usr/sbin/ar6014-fwextract" "$P_BASE/usr/bin/"
else
	echo "build-apk-repo: missing ar6014-fwextract in $BR_OUT/target" >&2
	exit 1
fi
cp "$REPO/alpine/openrc/"l3ds-*     "$P_BASE/etc/init.d/"
chmod 644 "$P_BASE/usr/lib/linux3ds/common.sh" "$P_BASE/etc/profile.d/l3ds-desktop-hint.sh" "$P_BASE/etc/profile.d/l3ds-tz.sh"
chmod 755 "$P_BASE/usr/lib/linux3ds/redact" "$P_BASE/usr/lib/linux3ds/udhcpc.script" \
          "$P_BASE/usr/bin/"* "$P_BASE/usr/sbin/"* "$P_BASE/etc/init.d/"l3ds-*

# 3. linux3ds-osk (ctr-osk keyboard/trackpad, ctr-mouse circle pad, ctr-powerd)
P_OSK="$STAGE/osk"
mkdir -p "$P_OSK/usr/sbin"
for b in ctr-osk ctr-mouse ctr-powerd; do
	cp "$BR_OUT/target/usr/sbin/$b" "$P_OSK/usr/sbin/$b"
	chmod 755 "$P_OSK/usr/sbin/$b"
done

# 4. linux3ds-desktop (ctr-xbridge, l3ds-power-dialog, Alpine desktop/browser launchers & configs)
P_DESK="$STAGE/desktop"
mkdir -p "$P_DESK/usr/bin"
cp -a "$REPO/rootfs/desktop-data/usr/." "$P_DESK/usr/"
cp "$REPO/alpine/scripts/desktop"   "$P_DESK/usr/bin/desktop"
cp "$REPO/alpine/scripts/browser-x" "$P_DESK/usr/bin/browser-x"
for b in ctr-xbridge l3ds-power-dialog; do
	if [ -x "$BR_OUT/xfce-root/usr/bin/$b" ]; then
		cp "$BR_OUT/xfce-root/usr/bin/$b" "$P_DESK/usr/bin/$b"
	elif [ -x "$BR_OUT/target/usr/bin/$b" ]; then
		cp "$BR_OUT/target/usr/bin/$b" "$P_DESK/usr/bin/$b"
	else
		echo "build-apk-repo: missing $b binary in $BR_OUT" >&2
		exit 1
	fi
done
chmod 755 "$P_DESK/usr/bin/"* "$P_DESK/usr/libexec/l3ds/"*

cat > "$STAGE/manifest.json" <<EOF
[
  {
    "pkgname": "linux3ds-kernel-modules",
    "pkgver": "$KMOD_VER",
    "pkgdesc": "Nintendo 3DS Linux kernel modules ($KREL)",
    "depends": [],
    "provides": [],
    "root": "$P_KMOD"
  },
  {
    "pkgname": "linux3ds-base",
    "pkgver": "$L3DS_VER",
    "pkgdesc": "Nintendo 3DS WiFi helper, AR6014 extractor, shutdown tools and OpenRC services",
    "depends": ["busybox", "openrc", "wpa_supplicant", "iw", "wireless-regdb", "dropbear", "so:libc.musl-armhf.so.1"],
    "provides": ["cmd:ar6014-fwextract=$L3DS_VER", "cmd:wifi=$L3DS_VER", "cmd:wifi-test=$L3DS_VER", "cmd:l3ds-clock=$L3DS_VER", "cmd:bye=$L3DS_VER", "cmd:home=$L3DS_VER", "cmd:l3ds-desktop=$L3DS_VER"],
    "root": "$P_BASE"
  },
  {
    "pkgname": "linux3ds-osk",
    "pkgver": "$L3DS_VER",
    "pkgdesc": "Nintendo 3DS touch keyboard (ctr-osk), circle-pad mouse (ctr-mouse) and power daemon",
    "depends": ["linux3ds-base", "so:libc.musl-armhf.so.1"],
    "provides": ["cmd:ctr-osk=$L3DS_VER", "cmd:ctr-mouse=$L3DS_VER", "cmd:ctr-powerd=$L3DS_VER"],
    "root": "$P_OSK"
  },
  {
    "pkgname": "linux3ds-desktop",
    "pkgver": "$L3DS_VER",
    "pkgdesc": "Nintendo 3DS Xvfb display bridge (ctr-xbridge), power dialog and 400x240 desktop configs",
    "depends": ["linux3ds-base", "linux3ds-osk", "xvfb", "dbus", "dbus-x11", "so:libX11.so.6", "so:libXdamage.so.1", "so:libXext.so.6", "so:libXfixes.so.3", "so:libXtst.so.6", "so:libgtk-3.so.0", "so:libc.musl-armhf.so.1"],
    "provides": ["cmd:ctr-xbridge=$L3DS_VER", "cmd:l3ds-power-dialog=$L3DS_VER", "cmd:desktop=$L3DS_VER"],
    "root": "$P_DESK"
  }
]
EOF

rm -rf "$REPO_OUT"
KEY_ARGS=()
[ -n "${L3DS_APK_KEY:-}" ] && KEY_ARGS=(--key "$L3DS_APK_KEY")
python3 "$REPO/scripts/build-apk-repo.py" \
	--manifest "$STAGE/manifest.json" \
	--out "$REPO_OUT" \
	"${KEY_ARGS[@]}"

ls -lh "$REPO_OUT" "$REPO_OUT/armhf"
