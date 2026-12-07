#!/bin/bash
# Build the two host tools the CIA needs from pinned public sources:
#   makerom 0.18.4     3DSGuy/Project_CTR tag makerom-v0.18.4
#   bannertool 1.2.3   carstene1ns/3ds-bannertool tag 1.2.3
# (the same versions the v0.4.x CIAs were made with). bannertool's CMake
# file wants CMake >= 3.28, so it is compiled directly with the same
# per-target definitions instead.
#   usage: ci/build-3ds-tools.sh <install-bin-dir>
set -euo pipefail
DEST=$(mkdir -p "$1" && cd "$1" && pwd)
MAKEROM_COMMIT=c0488dcb6c3048e6a519716f2b21e2c65859ca75	# makerom-v0.18.4
BANNERTOOL_COMMIT=da573b13418acd0ac1803b43b30e8a155e5f83e2	# 1.2.3
JOBS=${JOBS:-$(nproc)}
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT

fetch() { # repo commit dir
	git init -q "$3"
	git -C "$3" fetch -q --depth 1 "$1" "$2"
	git -C "$3" checkout -q FETCH_HEAD
	[ "$(git -C "$3" rev-parse HEAD)" = "$2" ] || { echo "$1: not $2" >&2; exit 1; }
}

fetch https://github.com/3DSGuy/Project_CTR.git "$MAKEROM_COMMIT" "$W/ctr"
make -C "$W/ctr/makerom" -j"$JOBS" deps >/dev/null
make -C "$W/ctr/makerom" -j"$JOBS" >/dev/null
install -m755 "$W/ctr/makerom/bin/makerom" "$DEST/makerom"

fetch https://github.com/carstene1ns/3ds-bannertool.git "$BANNERTOOL_COMMIT" "$W/bt"
S=$W/bt/source
CXX=(g++ -std=c++17 -O2 -DNDEBUG)
"${CXX[@]}" -c "$S/pc/stb_image.cpp"  -o "$W/stb_image.o"
"${CXX[@]}" -c "$S/pc/stb_vorbis.cpp" -o "$W/stb_vorbis.o"
"${CXX[@]}" -c "$S/pc/dr_wav.cpp"     -o "$W/dr_wav.o"
"${CXX[@]}" -Wall -Wextra -DVERSION='"1.2.3"' -I"$S" -I"$S/pc" \
	-DSTBI_ONLY_PNG -DSTBI_NO_LINEAR -DSTBI_NO_STDIO \
	-DSTB_VORBIS_NO_PUSHDATA_API -DSTB_VORBIS_NO_STDIO -DDR_WAV_NO_STDIO \
	-o "$DEST/bannertool" \
	"$S/main.cpp" "$S/log.cpp" "$S/types.cpp" "$S/utils.cpp" \
	"$S/3ds/cbmd.cpp" "$S/3ds/cwav.cpp" "$S/3ds/lz11.cpp" \
	"$W/stb_image.o" "$W/stb_vorbis.o" "$W/dr_wav.o"
"$DEST/makerom" 2>&1 | head -n1 || true
"$DEST/bannertool" 2>&1 | head -n1 || true
