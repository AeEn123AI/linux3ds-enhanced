#!/bin/sh
# buildroot post-image: pack the desktop/browser files into desktop.sqfs.
set -e
: "${BINARIES_DIR:?}" "${BASE_DIR:?}" "${HOST_DIR:?}"
DSK="$BASE_DIR/desktop-root"
[ -d "$DSK/usr" ] || { echo "post-image: no desktop files"; exit 0; }
rm -f "$BINARIES_DIR/desktop.sqfs"
"$HOST_DIR/bin/mksquashfs" "$DSK" "$BINARIES_DIR/desktop.sqfs" \
	-all-root -comp xz -b 256K -noappend -no-progress -quiet
ls -l "$BINARIES_DIR/desktop.sqfs"
