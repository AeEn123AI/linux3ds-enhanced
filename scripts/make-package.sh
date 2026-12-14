#!/bin/bash
# Assemble the SD card package for real-hardware testing:
#   package/sd/...                (copy onto the SD card root)
#   package/linux3ds-enhanced-sd.zip  (same, zipped)
set -euo pipefail
. "$(dirname "$0")/env.sh"
P="$REPO/package"
SDP="$P/sd"
rm -rf "$SDP" "$P/linux3ds-enhanced-sd.zip"; mkdir -p "$SDP/luma/payloads" "$SDP/linux"
cp -r "$REPO/sd-template/." "$SDP/"

INITRD="$OUT/buildroot/images/rootfs.cpio.gz"
cp "$OUT/boot/linux3ds_enhanced.firm" "$SDP/luma/payloads/"
cp "$OUT/boot/arm9linuxfw.bin" "$SDP/linux/"
cp "$KOUT/arch/arm/boot/zImage" "$SDP/linux/"
cp "$INITRD" "$SDP/linux/initramfs.cpio.gz"
# Browser/Desktop mode files (loop-mounted from the SD card, never in RAM
# as a whole): see rootfs/br2-external/board/linux3ds/split-desktop.sh
for img in desktop.sqfs xfce.sqfs; do
	if [ -f "$OUT/buildroot/images/$img" ]; then
		cp "$OUT/buildroot/images/$img" "$SDP/linux/"
	fi
done

# Local signed Alpine armhf APK repo (our 3DS daemons, OpenRC services & kernel modules)
APK_REPO_OUT="$SDP/linux/l3ds-repo" "$REPO/scripts/build-apk-repo.sh"

# firm_linux_loader puts the initramfs at 0x27800000 and the DTs reserve
# 8 MiB there; tell the kernel the exact size, and boot from it.
size=$(stat -c %s "$INITRD")
[ "$size" -le $((8 << 20)) ] || { echo "initramfs too large ($size > 8 MiB)" >&2; exit 1; }
for m in ctr ktr; do
	dtb="$SDP/linux/nintendo3ds_$m.dtb"
	cp "$KOUT/arch/arm/boot/dts/nintendo3ds/nintendo3ds_$m.dtb" "$dtb"
	args=$(fdtget "$dtb" /chosen bootargs)
	args=$(echo "$args" | tr ' ' '\n' | grep -v -E '^(root=.*|rootwait|rw|ro|init=.*|)$' | tr '\n' ' ')
	args="${args}fbcon=map:0 rdinit=/init loglevel=6 panic=0"
	fdtput -t s "$dtb" /chosen bootargs "$args"
	fdtput -t x "$dtb" /chosen linux,initrd-start 0x27800000
	fdtput -t x "$dtb" /chosen linux,initrd-end $(printf '0x%x' $((0x27800000 + size)))
	echo "$m: bootargs: $(fdtget "$dtb" /chosen bootargs)"
done
"$REPO/scripts/check-safety.sh" dtb "$SDP"/linux/*.dtb
"$REPO/scripts/check-safety.sh" arm9fw "$SDP/linux/arm9linuxfw.bin"
cp "$REPO/docs/HW_TEST.md" "$SDP/README-linux3ds-enhanced.txt"
"$REPO/scripts/check-safety.sh" package "$SDP"

BUILT=$(date -u ${SOURCE_DATE_EPOCH:+-d "@$SOURCE_DATE_EPOCH"} +%Y-%m-%dT%H:%MZ)
{
	echo "linux3ds-enhanced package built $BUILT"
	echo "kernel: $(cat "$KOUT/include/config/kernel.release")"
	echo "linux:  $(git -C "$KSRC" describe --always --dirty) ($(git -C "$KSRC" log -1 --format=%s))"
	echo "loader: $(git -C "$SRC/fll" rev-parse --short HEAD)  arm9linuxfw: $(git -C "$SRC/a9fw" rev-parse --short HEAD)"
	echo "repo:   $(git -C "$REPO" rev-parse --short HEAD)"
	echo
	(cd "$SDP" && find . -type f | LC_ALL=C sort | xargs sha256sum)
} > "$SDP/linux/BUILD-INFO.txt"
(cd "$SDP" && l3ds_zip ../linux3ds-enhanced-sd.zip)
ls -l "$P/linux3ds-enhanced-sd.zip"
