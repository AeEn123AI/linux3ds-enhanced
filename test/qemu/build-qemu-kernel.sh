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
"${QMAKE[@]}" zImage arm/arm-realview-eb-11mp-ctrevb.dtb
echo "qemu kernel: $QOUT/arch/arm/boot/zImage"
