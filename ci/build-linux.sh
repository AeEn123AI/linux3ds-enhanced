#!/bin/bash
# Runs inside ci/Dockerfile.debian (see ci/run-in-debian.sh): the whole
# non-launcher build, from pinned public sources only.
#   usage: ci/build-linux.sh release   kernel, rootfs, loader, SD package
#          ci/build-linux.sh qemu      kernel, rootfs, QEMU test kernel + hostapd
# Uses /work/src, /work/out and the caches in /work/cache (buildroot dl/,
# ccache for the kernel and for buildroot). Results go to /work/artifacts.
set -euo pipefail
MODE=${1:?release|qemu}
cd /repo
mkdir -p /work/home /work/cache/dl /work/artifacts
git config --global --add safe.directory '*'
export SRC=/work/src OUT=/work/out JOBS=${JOBS:-$(nproc)}
export LINUX3DS_CCACHE=1 CCACHE_DIR=/work/cache/ccache-kernel CCACHE_MAXSIZE=1G
export LINUX3DS_BR_CCACHE=1 BR2_CCACHE_DIR=/work/cache/ccache-br
export BR2_DL_DIR=/work/cache/dl
echo "SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-unset} JOBS=$JOBS"

step() { # name command...
	local name=$1 t0=$SECONDS; shift
	echo "::group::$name"
	"$@"
	echo "::endgroup::"
	echo "TIMING $name $((SECONDS - t0))s" | tee -a /work/artifacts/timings.txt
}
: > /work/artifacts/timings.txt

step fetch-sources scripts/fetch-sources.sh
step build-kernel scripts/build-kernel.sh
step build-rootfs scripts/build-rootfs.sh
echo "kernel ccache:"; ccache -s -d /work/cache/ccache-kernel || true
# buildroot's ccache is patched to read BR_CACHE_DIR instead of CCACHE_DIR
B=$OUT/buildroot/host/bin/ccache
if [ -x "$B" ]; then echo "buildroot ccache:"; BR_CACHE_DIR=$BR2_CCACHE_DIR "$B" -s || true; fi

A=/work/artifacts
cp "$OUT/kernel/.config" "$A/kernel.config"
cp "$OUT/buildroot/.config" "$A/buildroot.config"
case "$MODE" in
release)
	step build-boot scripts/build-boot.sh
	step make-package scripts/make-package.sh
	cp package/linux3ds-enhanced-sd.zip "$A/"
	cp "$OUT/kernel/include/config/kernel.release" "$A/"
	;;
qemu)
	step build-qemu-kernel test/qemu/build-qemu-kernel.sh
	step build-hostapd test/qemu/build-hostapd.sh
	# just what test/qemu/*.sh read from $OUT
	Q=$A/qemu-out
	mkdir -p "$Q/buildroot/images" "$Q/kernel-qemu/arch/arm/boot/dts/arm" "$Q/hostapd-test"
	cp "$OUT"/buildroot/images/{rootfs.cpio.gz,desktop.sqfs,xfce.sqfs} "$Q/buildroot/images/"
	cp "$OUT/kernel-qemu/arch/arm/boot/zImage" "$Q/kernel-qemu/arch/arm/boot/"
	cp "$OUT/kernel-qemu/arch/arm/boot/dts/arm/arm-realview-eb-11mp-ctrevb.dtb" \
		"$Q/kernel-qemu/arch/arm/boot/dts/arm/"
	cp -a "$OUT/modules-qemu" "$Q/"
	cp "$OUT/hostapd-test/hostapd" "$Q/hostapd-test/"
	;;
*) echo "unknown mode $MODE" >&2; exit 2 ;;
esac
cat /work/artifacts/timings.txt
