#!/bin/sh
# buildroot post-build: add the kernel modules, drop services we replace.
set -e
TARGET_DIR=$1
: "${LINUX3DS_MODULES:?set LINUX3DS_MODULES to the kernel modules_install dir}"
rm -rf "$TARGET_DIR/lib/modules"
mkdir -p "$TARGET_DIR/lib/modules"
cp -a "$LINUX3DS_MODULES/lib/modules/." "$TARGET_DIR/lib/modules/"
# we log /dev/kmsg to the SD card ourselves and start dropbear on demand
rm -f "$TARGET_DIR/etc/init.d/S01syslogd" "$TARGET_DIR/etc/init.d/S02klogd" \
      "$TARGET_DIR/etc/init.d/S50dropbear"
chmod 755 "$TARGET_DIR/init" "$TARGET_DIR/etc/init.d/S05sd" "$TARGET_DIR/etc/init.d/S15osk" \
          "$TARGET_DIR/etc/init.d/S30wifi" "$TARGET_DIR/etc/init.d/S40ssh" \
          "$TARGET_DIR/usr/sbin/wifi-test" "$TARGET_DIR/usr/sbin/wifi" \
          "$TARGET_DIR/usr/sbin/bye" "$TARGET_DIR/usr/sbin/home" \
          "$TARGET_DIR/usr/sbin/l3ds-alpine-provision" \
          "$TARGET_DIR/usr/sbin/l3ds-alpine-grow" \
          "$TARGET_DIR/usr/sbin/l3ds-clock" \
          "$TARGET_DIR/etc/init.d/S50ui" "$TARGET_DIR/usr/sbin/desktop-mount" \
          "$TARGET_DIR/etc/init.d/S16power" "$TARGET_DIR/usr/sbin/power-button" \
          "$TARGET_DIR/usr/bin/browser" \
          "$TARGET_DIR/usr/lib/linux3ds/redact" \
          "$TARGET_DIR/usr/share/udhcpc/default.script"
# record what is inside, for the test report
date -u +%Y-%m-%dT%H:%MZ > "$TARGET_DIR/etc/linux3ds-build"
# Browser/Desktop packages -> desktop.sqfs (see split-desktop.sh)
"$(dirname "$0")/split-desktop.sh" "$TARGET_DIR"
