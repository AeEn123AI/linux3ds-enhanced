#!/bin/sh
# Move the files of every non-base package out of the initramfs target dir
# into $BASE_DIR/desktop-root (kept across builds), which post-image.sh packs
# into desktop.sqfs. Shared libraries a base binary needs are moved back, so
# the initramfs always stays self-contained.
set -e
TARGET_DIR=$1
: "${BUILD_DIR:?}" "${BASE_DIR:?}"
DSK="$BASE_DIR/desktop-root"
LIST="$BUILD_DIR/packages-file-list.txt"
BASE_PKGS=" ar6014-fwextract busybox ctr-osk dropbear ifupdown-scripts initscripts iw libnl skeleton skeleton-init-common skeleton-init-sysv toolchain-external-bootlin urandom-scripts wireless-regdb wpa_supplicant "
mkdir -p "$DSK"
[ -f "$LIST" ] || exit 0

# files owned by base packages (never move those, even if a desktop package
# touched them too)
awk -F, -v base="$BASE_PKGS" 'index(base, " " $1 " ") { print substr($0, length($1) + 2) }' "$LIST" | sort -u > "$BUILD_DIR/.l3ds-base-files"
awk -F, -v base="$BASE_PKGS" '!index(base, " " $1 " ") { print substr($0, length($1) + 2) }' "$LIST" | sort -u > "$BUILD_DIR/.l3ds-dsk-all"
comm -23 "$BUILD_DIR/.l3ds-dsk-all" "$BUILD_DIR/.l3ds-base-files" > "$BUILD_DIR/.l3ds-dsk-files"

moved=0
while IFS= read -r f; do
	f=${f#./}
	[ -n "$f" ] || continue
	src="$TARGET_DIR/$f"
	if [ -e "$src" ] || [ -L "$src" ]; then
		[ -d "$src" ] && [ ! -L "$src" ] && continue
		mkdir -p "$DSK/$(dirname "$f")"
		rm -rf "$DSK/$f"
		mv "$src" "$DSK/$f"
		moved=$((moved + 1))
	fi
done < "$BUILD_DIR/.l3ds-dsk-files"
# drop now-empty directories left behind in the initramfs
find "$TARGET_DIR/usr" -depth -type d -empty -delete 2>/dev/null || true

# keep the initramfs self-contained: bring back any library a base ELF needs
RE=$(ls "$HOST_DIR"/bin/*-readelf 2>/dev/null | head -n1)
[ -n "$RE" ] || RE=readelf
need_back() {
	find "$TARGET_DIR" -type f \( -perm -u+x -o -name '*.so*' \) 2>/dev/null |
	while IFS= read -r e; do
		"$RE" -d "$e" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p'
	done | sort -u | while IFS= read -r lib; do
		for d in lib usr/lib; do
			[ -e "$TARGET_DIR/$d/$lib" ] && continue 2
		done
		for d in lib usr/lib; do
			[ -e "$DSK/$d/$lib" ] && echo "$d/$lib" && continue 2
		done
		echo "split-desktop: WARNING: $lib needed by the initramfs is missing" >&2
	done
}
for pass in 1 2 3; do
	back=$(need_back)
	[ -n "$back" ] || break
	for l in $back; do
		# the soname symlink and its target
		real=$(readlink -f "$DSK/$l")
		cp -a "$DSK/$l" "$TARGET_DIR/$l"
		[ -f "$real" ] && cp -a "$real" "$TARGET_DIR/$(dirname "$l")/" || true
		echo "split-desktop: kept $l in the initramfs (needed by a base binary)"
	done
done
echo "split-desktop: moved $moved files to $DSK ($(du -sh "$DSK" | cut -f1))"
