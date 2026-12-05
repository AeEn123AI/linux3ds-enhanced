#!/bin/bash
# Build the QEMU realview-eb-mpcore test kernel from the same source tree.
set -euo pipefail
. "$(dirname "$0")/../../scripts/env.sh"
QOUT="$OUT/kernel-qemu"
QMAKE=(make -C "$KSRC" O="$QOUT" ARCH=arm CROSS_COMPILE=arm-linux-gnueabi- -j"$JOBS")
mkdir -p "$QOUT"
"${QMAKE[@]}" realview_defconfig >/dev/null
"$KSRC/scripts/kconfig/merge_config.sh" -m -O "$QOUT" "$QOUT/.config" \
	"$REPO/test/qemu/realview.fragment" >/dev/null
"${QMAKE[@]}" olddefconfig >/dev/null
"${QMAKE[@]}" zImage modules arm/arm-realview-eb-11mp-ctrevb.dtb
rm -rf "$OUT/modules-qemu"
"${QMAKE[@]}" INSTALL_MOD_PATH="$OUT/modules-qemu" INSTALL_MOD_STRIP=1 modules_install >/dev/null
echo "qemu kernel: $QOUT/arch/arm/boot/zImage"
