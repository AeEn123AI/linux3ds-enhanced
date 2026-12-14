#!/bin/bash
# Build zImage, DTBs and modules for the 3DS (v7.3.7 + 3DS + WiFi patches).
set -euo pipefail
. "$(dirname "$0")/env.sh"

mkdir -p "$KOUT"
"${KMAKE[@]}" nintendo3ds_defconfig >/dev/null
"$KSRC/scripts/kconfig/merge_config.sh" -m -O "$KOUT" "$KOUT/.config" \
	"$REPO/configs/linux3ds-wifi.fragment" >/dev/null
"${KMAKE[@]}" olddefconfig >/dev/null

# merge_config only warns when a symbol does not stick; make that fatal for
# the lines that matter.
"$REPO/scripts/check-safety.sh" kconfig "$KOUT/.config"
# Browser/Desktop mode and loop-mounted distro rootfs need these
for o in CONFIG_SQUASHFS_XZ CONFIG_OVERLAY_FS CONFIG_BLK_DEV_LOOP CONFIG_EXT4_FS CONFIG_INPUT_UINPUT \
	CONFIG_SOFTLOCKUP_DETECTOR CONFIG_DETECT_HUNG_TASK CONFIG_NINTENDO3DS_BOOTTRACE; do
	grep -q "^$o=y" "$KOUT/.config" || { echo "kernel: $o did not stick" >&2; exit 1; }
done

"${KMAKE[@]}" zImage dtbs modules

rm -rf "$OUT/modules"
"${KMAKE[@]}" INSTALL_MOD_PATH="$OUT/modules" INSTALL_MOD_STRIP=1 \
	modules_install >/dev/null
"$REPO/scripts/check-safety.sh" dtb "$KOUT/arch/arm/boot/dts/nintendo3ds/"*.dtb
echo "kernel: $KOUT/arch/arm/boot/zImage"
