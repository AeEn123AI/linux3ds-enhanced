#!/bin/bash
# Build the initramfs (buildroot 2026.11 + br2-external) with the kernel
# modules from build-kernel.sh.
set -euo pipefail
. "$(dirname "$0")/env.sh"
BR="$SRC/buildroot"
BOUT="$OUT/buildroot"
export LINUX3DS_MODULES="$OUT/modules"
[ -d "$LINUX3DS_MODULES/lib/modules" ] || { echo "run build-kernel.sh first" >&2; exit 1; }
mkdir -p "$BOUT"
make -C "$BR" O="$BOUT" BR2_EXTERNAL="$REPO/rootfs/br2-external" linux3ds_wifi_defconfig
# Optional (CI): LINUX3DS_BR_CCACHE=1 turns on buildroot's ccache (cache dir
# from $BR2_CCACHE_DIR). Build-speed only, the images stay the same.
if [ "${LINUX3DS_BR_CCACHE:-0}" = 1 ]; then
	printf 'BR2_CCACHE=y\nBR2_CCACHE_INITIAL_SETUP="--max-size=3G"\n' >> "$BOUT/.config"
	make -C "$BOUT" olddefconfig >/dev/null
	grep -q '^BR2_CCACHE=y' "$BOUT/.config" || { echo "BR2_CCACHE did not stick" >&2; exit 1; }
fi
# modules may have changed: always redo the target finalize step
make -C "$BOUT" BR2_JLEVEL="$JOBS"
ls -l "$BOUT/images/rootfs.cpio.gz"
