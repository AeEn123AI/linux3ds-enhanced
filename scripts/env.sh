# Common settings for the linux3ds-enhanced build scripts (repo formerly linux3ds-wifi). Source this file.
# Everything large lives outside the repo (VM disk is tight).
: "${SRC:=$HOME/linux3ds-src}"          # source checkouts
: "${OUT:=$HOME/linux3ds-build}"        # build output (out-of-tree)
: "${JOBS:=4}"                          # 1.6 GB RAM VM: keep this modest
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KSRC="$SRC/linux"
KOUT="$OUT/kernel"
KMAKE=(make -C "$KSRC" O="$KOUT" ARCH=arm CROSS_COMPILE=arm-linux-gnueabi- -j"$JOBS")
# Optional (CI): LINUX3DS_CCACHE=1 compiles the kernel through ccache.
if [ "${LINUX3DS_CCACHE:-0}" = 1 ]; then
	KMAKE+=(CC="ccache arm-linux-gnueabi-gcc")
fi
# Optional (CI): with SOURCE_DATE_EPOCH set, pin the kernel's build
# timestamp/user/host (they end up in /proc/version and the zImage).
if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
	export KBUILD_BUILD_TIMESTAMP="$(date -u -d "@$SOURCE_DATE_EPOCH" '+%a %b %e %H:%M:%S UTC %Y')"
	export KBUILD_BUILD_USER=linux3ds KBUILD_BUILD_HOST=linux3ds-enhanced
fi
export SRC OUT JOBS REPO KSRC KOUT

# Deterministic zip of the current directory into $1: sorted entries, no
# extra attributes, and all mtimes set to SOURCE_DATE_EPOCH when it is set.
l3ds_zip() {
	local zipfile=$1
	if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
		find . -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
	fi
	rm -f "$zipfile"
	find . -mindepth 1 | sed 's|^\./||' | LC_ALL=C sort | TZ=UTC zip -q -X -@ "$zipfile"
}
