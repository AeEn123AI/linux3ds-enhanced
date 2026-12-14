#!/bin/sh
# Split the target dir three ways (post-build):
#   base packages            stay in the initramfs (RAM)
#   browser packages         -> $BASE_DIR/desktop-root -> /linux/desktop.sqfs
#   everything else (X, GTK, Xfce, IceWM)
#                            -> $BASE_DIR/xfce-root    -> /linux/xfce.sqfs
# Shared libraries a base binary needs are moved back into the initramfs,
# and libraries a browser binary needs are moved into desktop.sqfs (which is
# also mounted, underneath xfce.sqfs, in desktop mode).
set -e
TARGET_DIR=$1
: "${BUILD_DIR:?}" "${BASE_DIR:?}"
DSK="$BASE_DIR/desktop-root"
XFC="$BASE_DIR/xfce-root"
LIST="$BUILD_DIR/packages-file-list.txt"
BASE_PKGS=" ar6014-fwextract busybox ctr-osk dropbear e2fsprogs ifupdown-scripts initscripts iw libnl skeleton skeleton-init-common skeleton-init-sysv toolchain-external-bootlin urandom-scripts util-linux-libs wireless-regdb wpa_supplicant "
BROWSER_PKGS=" ca-certificates dejavu expat freetype libcurl libjpeg libopenssl libpng libzlib netsurf sdl "
mkdir -p "$DSK" "$XFC"
[ -f "$LIST" ] || exit 0

owned() { # package-list -> files owned by those packages
	awk -F, -v set="$1" 'index(set, " " $1 " ") { print substr($0, length($1) + 2) }' "$LIST" | sort -u
}
owned "$BASE_PKGS" > "$BUILD_DIR/.l3ds-base-files"
owned "$BROWSER_PKGS" > "$BUILD_DIR/.l3ds-brw-all"
awk -F, '{ print substr($0, length($1) + 2) }' "$LIST" | sort -u > "$BUILD_DIR/.l3ds-all"
comm -23 "$BUILD_DIR/.l3ds-brw-all" "$BUILD_DIR/.l3ds-base-files" > "$BUILD_DIR/.l3ds-dsk-files"
comm -23 "$BUILD_DIR/.l3ds-all" "$BUILD_DIR/.l3ds-base-files" |
	comm -23 - "$BUILD_DIR/.l3ds-brw-all" > "$BUILD_DIR/.l3ds-xfc-files"

move_list() { # list destdir
	local n=0
	while IFS= read -r f; do
		f=${f#./}
		[ -n "$f" ] || continue
		src="$TARGET_DIR/$f"
		if [ -e "$src" ] || [ -L "$src" ]; then
			[ -d "$src" ] && [ ! -L "$src" ] && continue
			mkdir -p "$2/$(dirname "$f")"
			rm -rf "$2/$f"
			mv "$src" "$2/$f"
			n=$((n + 1))
		fi
	done < "$1"
	echo $n
}
moved_d=$(move_list "$BUILD_DIR/.l3ds-dsk-files" "$DSK")
moved_x=$(move_list "$BUILD_DIR/.l3ds-xfc-files" "$XFC")
# anything else that is new in /usr (hooks, icon caches, ...) belongs to X
find "$TARGET_DIR/usr/share/icons" "$TARGET_DIR/usr/share/mime" "$TARGET_DIR/usr/lib/gdk-pixbuf-2.0" \
	"$TARGET_DIR/usr/share/glib-2.0" "$TARGET_DIR/usr/lib/gio" -type f 2>/dev/null |
while IFS= read -r f; do
	r=${f#"$TARGET_DIR"/}
	mkdir -p "$XFC/$(dirname "$r")"
	mv "$f" "$XFC/$r"
done
# small screen: keep 16..32 px icons only, no SVGs (no SVG loader on the
# 3DS) and no Adwaita cursor theme (the X core cursors are used instead)
ICONS="$XFC/usr/share/icons"
if [ -d "$ICONS/Adwaita" ]; then
	for d in 48x48 64x64 96x96 256x256 512x512 scalable cursors; do
		rm -rf "$ICONS/Adwaita/$d"
	done
	sed -i -e 's/^Directories=.*//' "$ICONS/Adwaita/index.theme"
	dirs=$(cd "$ICONS/Adwaita" && find . -mindepth 2 -maxdepth 2 -type d | sed 's|^\./||' | sort | tr '\n' ',' | sed 's/,$//')
	sed -i "s|^\[Icon Theme\]$|[Icon Theme]\nDirectories=$dirs|" "$ICONS/Adwaita/index.theme"
fi
for t in "$ICONS"/*/; do
	[ -f "$t/index.theme" ] && "$HOST_DIR/bin/gtk-update-icon-cache" -f -q "$t" 2>/dev/null || true
done
# init scripts of desktop packages (e.g. dbus) must not run at boot
rm -rf "$XFC/etc/init.d" "$DSK/etc/init.d"
# drop now-empty directories left behind in the initramfs
find "$TARGET_DIR/usr" -depth -type d -empty -delete 2>/dev/null || true
# buildroot's target-finalize writes here on every build (glib schemas)
mkdir -p "$TARGET_DIR/usr/share/glib-2.0/schemas"

RE=$(ls "$HOST_DIR"/bin/*-readelf 2>/dev/null | head -n1)
[ -n "$RE" ] || RE=readelf
# needs ROOT: print "dir/lib" for every library an ELF under ROOT needs that
# is not already in ROOT (or in the initramfs) but exists in FROM
needs() { # root from
	find "$1" -type f \( -perm -u+x -o -name '*.so*' \) 2>/dev/null |
	while IFS= read -r e; do
		"$RE" -d "$e" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p'
	done | sort -u | while IFS= read -r lib; do
		for d in lib usr/lib; do
			[ -e "$1/$d/$lib" ] && continue 2
			[ -e "$TARGET_DIR/$d/$lib" ] && continue 2
		done
		for d in lib usr/lib; do
			[ -e "$2/$d/$lib" ] && echo "$d/$lib" && continue 2
		done
		true
	done
}
pull() { # root from: move the needed libs (and their real files) to root
	for pass in 1 2 3 4; do
		back=$(needs "$1" "$2")
		[ -n "$back" ] || break
		for l in $back; do
			real=$(readlink -f "$2/$l")
			mkdir -p "$1/$(dirname "$l")"
			if [ "$1" = "$TARGET_DIR" ]; then
				cp -a "$2/$l" "$1/$l"
				[ -f "$real" ] && cp -a "$real" "$1/$(dirname "$l")/" || true
			else
				mv "$2/$l" "$1/$l"
				[ -f "$real" ] && mv "$real" "$1/$(dirname "$l")/" || true
			fi
			echo "split-desktop: $l -> ${1##*/}"
		done
	done
}
# initramfs must be self-contained, desktop.sqfs must work without xfce.sqfs
pull "$TARGET_DIR" "$DSK"
pull "$TARGET_DIR" "$XFC"
pull "$DSK" "$XFC"
find "$TARGET_DIR" -type f \( -perm -u+x -o -name '*.so*' \) 2>/dev/null |
while IFS= read -r e; do
	"$RE" -d "$e" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p'
done | sort -u | while IFS= read -r lib; do
	[ -e "$TARGET_DIR/lib/$lib" ] || [ -e "$TARGET_DIR/usr/lib/$lib" ] ||
		echo "split-desktop: WARNING: $lib needed by the initramfs is missing" >&2
done
echo "split-desktop: browser $moved_d files ($(du -sh "$DSK" | cut -f1)), desktop $moved_x files ($(du -sh "$XFC" | cut -f1))"
