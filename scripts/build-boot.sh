#!/bin/bash
# Build the patched firm_linux_loader (.firm payload) and arm9linuxfw.
set -euo pipefail
. "$(dirname "$0")/env.sh"
export PATH="$SRC/venv/bin:$PATH"		# firmtool
command -v firmtool >/dev/null || { echo "firmtool missing (see README)" >&2; exit 1; }
make -C "$SRC/fll" clean >/dev/null
make -C "$SRC/fll" CC=arm-none-eabi-gcc
make -C "$SRC/a9fw" clean >/dev/null
make -C "$SRC/a9fw"
"$REPO/scripts/check-safety.sh" loader "$SRC/fll/arm9/firm_linux_loader_arm9.elf"
"$REPO/scripts/check-safety.sh" arm9fw "$SRC/a9fw/a9fw.bin"
mkdir -p "$OUT/boot"
cp "$SRC/fll/firm_linux_loader.firm" "$OUT/boot/linux3ds_enhanced.firm"
cp "$SRC/a9fw/a9fw.bin" "$OUT/boot/arm9linuxfw.bin"
ls -l "$OUT/boot"
