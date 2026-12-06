#!/bin/bash
# Host unit test for the libnsfb linux surface: builds libnsfb's core +
# software plotters from a NetSurf 3.10 source tree with our surface and
# checks rotation / x-doubling / 16+32 bpp output in a file-backed fb.
# usage: run-host-test.sh /path/to/netsurf-all-3.10
set -euo pipefail
NS=${1:?netsurf-all-3.10 source dir}
L=$NS/libnsfb
D=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d)
SRCS="$L/src/libnsfb.c $L/src/dump.c $L/src/cursor.c $L/src/palette.c"
for f in api.c util.c generic.c 32bpp-xrgb8888.c 32bpp-xbgr8888.c 16bpp.c 8bpp.c; do
	SRCS="$SRCS $L/src/plot/$f"
done
SRCS="$SRCS $L/src/surface/surface.c $L/src/surface/ram.c $D/linux.c"
sed "s#/tmp/nstest/fb.bin#$T/fb.bin#g" "$D/test_surface.c" > "$T/t.c"
gcc -std=c99 -D_BSD_SOURCE -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200112L -O1 -g \
	-Wall -Wextra -Wno-unused-parameter -Werror=implicit-function-declaration \
	-fsanitize=address,undefined -I"$L/include" -I"$L/src" -I"$L/src/plot" \
	-o "$T/t" "$T/t.c" $SRCS
"$T/t"
rm -rf "$T"
