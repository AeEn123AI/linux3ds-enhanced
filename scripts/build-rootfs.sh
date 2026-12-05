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
# modules may have changed: always redo the target finalize step
make -C "$BOUT" BR2_JLEVEL="$JOBS"
ls -l "$BOUT/images/rootfs.cpio.gz"
