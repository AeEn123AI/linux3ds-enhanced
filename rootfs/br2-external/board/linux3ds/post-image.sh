#!/bin/sh
# buildroot post-image: pack the browser files into desktop.sqfs and the
# X / GTK / Xfce / IceWM files into xfce.sqfs (see split-desktop.sh).
set -e
: "${BINARIES_DIR:?}" "${BASE_DIR:?}" "${HOST_DIR:?}"
pack() { # dir image
	[ -d "$1/usr" ] || { echo "post-image: no files for $2"; return 0; }
	rm -f "$BINARIES_DIR/$2"
	"$HOST_DIR/bin/mksquashfs" "$1" "$BINARIES_DIR/$2" \
		-all-root -comp xz -b 256K -noappend -no-progress -quiet
	ls -l "$BINARIES_DIR/$2"
}
pack "$BASE_DIR/desktop-root" desktop.sqfs
pack "$BASE_DIR/xfce-root" xfce.sqfs
