# Common settings for the linux3ds-enhanced build scripts (repo formerly linux3ds-wifi). Source this file.
# Everything large lives outside the repo (VM disk is tight).
: "${SRC:=$HOME/linux3ds-src}"          # source checkouts
: "${OUT:=$HOME/linux3ds-build}"        # build output (out-of-tree)
: "${JOBS:=4}"                          # 1.6 GB RAM VM: keep this modest
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KSRC="$SRC/linux"
KOUT="$OUT/kernel"
KMAKE=(make -C "$KSRC" O="$KOUT" ARCH=arm CROSS_COMPILE=arm-linux-gnueabi- -j"$JOBS")
export SRC OUT JOBS REPO KSRC KOUT
