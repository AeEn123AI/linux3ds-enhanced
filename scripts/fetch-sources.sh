#!/bin/bash
# Recreate the source trees used by this project in $SRC (default
# ~/linux3ds-src) from pinned upstream commits plus patches/.
#
#   linux:  Linux v7.3.7 (stable) + the 3DS platform/WiFi commits of
#           Peugeot205GTI/linux-3DS (v7.2 based) cherry-picked on top,
#           + patches/linux/*
#   fll:    Peugeot205GTI/firm_linux_loader + patches/firm_linux_loader/*
#   a9fw:   Peugeot205GTI/arm9linuxfw + patches/arm9linuxfw/*
#   buildroot 2026.11
#   venv with firmtool (to build the .firm)
#
# usage: fetch-sources.sh [linux] [boot] [buildroot]   (default: all)
#   boot = firm_linux_loader + arm9linuxfw + firmtool venv
#
# Commits made here (cherry-picks, git am) get a fixed committer date, so a
# fresh fetch always gives the same commit hashes (they end up in the kernel
# release string, e.g. 7.3.7-00089-g<hash>).
set -euo pipefail
. "$(dirname "$0")/env.sh"

LINUX_3DS_REPO=https://github.com/Peugeot205GTI/linux-3DS.git
LINUX_3DS_COMMIT=bea91bcc5b67151eb439b31a73f53083dcd72c2b	# "nintendo3ds: fix KTR clock"
LINUX_3DS_BASE=8d3ae59288f1e7d58d76558a6ee96d533bc5019f	# v7.2 it is based on
STABLE_REPO=https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git
STABLE_TAG=v7.3.7
STABLE_COMMIT=c75c928bb4af01748aa107d9fb254e7ac79c49a9
FLL_REPO=https://github.com/Peugeot205GTI/firm_linux_loader.git
FLL_COMMIT=e5046868faf125bd1580ca1f24b63b823c5dd9ed
A9FW_REPO=https://github.com/Peugeot205GTI/arm9linuxfw.git
A9FW_COMMIT=95474297b6df406889bdf6cde02cba1024cb3ce3
BUILDROOT_TAG=2026.11
BUILDROOT_COMMIT=fdd5941e9753447802dc5fdcd67da3fc31f86659
FIRMTOOL_REPO=https://github.com/TuxSH/firmtool.git
FIRMTOOL_COMMIT=fdc7085c2394d87ce5dbdfecdf51423e1e7b00a1	# firmtool 1.4 ("2020 update")
PYCRYPTODOME_VERSION=4.7.0
GIT=(git -c user.name=linux3ds-wifi -c user.email=linux3ds-wifi@localhost)
export GIT_COMMITTER_DATE="2026-01-01T00:00:00Z"

want() { local w; for w in "${PARTS[@]}"; do [ "$w" = "$1" ] && return 0; done; return 1; }
PARTS=("$@"); [ ${#PARTS[@]} -gt 0 ] || PARTS=(linux boot buildroot)

mkdir -p "$SRC"
if want linux && [ ! -d "$KSRC/.git" ]; then
	git clone --depth 150 --single-branch "$LINUX_3DS_REPO" "$KSRC"
	git -C "$KSRC" fetch --depth 1 "$STABLE_REPO" tag "$STABLE_TAG"
	[ "$(git -C "$KSRC" rev-parse "$STABLE_TAG^{commit}")" = "$STABLE_COMMIT" ] ||
		{ echo "$STABLE_TAG is not $STABLE_COMMIT" >&2; exit 1; }
	git -C "$KSRC" checkout -q -b 3ds-7.3 "$STABLE_TAG"
	for c in $(git -C "$KSRC" rev-list --reverse --no-merges "$LINUX_3DS_BASE..$LINUX_3DS_COMMIT"); do
		"${GIT[@]}" -C "$KSRC" cherry-pick -x "$c" >/dev/null
	done
	"${GIT[@]}" -C "$KSRC" am -q "$REPO"/patches/linux/*.patch
fi
want boot && for spec in "fll $FLL_REPO $FLL_COMMIT firm_linux_loader" "a9fw $A9FW_REPO $A9FW_COMMIT arm9linuxfw"; do
	set -- $spec
	if [ ! -d "$SRC/$1/.git" ]; then
		git clone -q --recursive "$2" "$SRC/$1"
		git -C "$SRC/$1" checkout -q -b linux3ds-wifi "$3"
		"${GIT[@]}" -C "$SRC/$1" am -q "$REPO"/patches/"$4"/*.patch
	fi
done
want buildroot && { [ -d "$SRC/buildroot" ] || git clone -q --depth 1 -b "$BUILDROOT_TAG" \
	https://gitlab.com/buildroot.org/buildroot.git "$SRC/buildroot"
	[ "$(git -C "$SRC/buildroot" rev-parse HEAD)" = "$BUILDROOT_COMMIT" ] ||
		{ echo "buildroot $BUILDROOT_TAG is not $BUILDROOT_COMMIT" >&2; exit 1; }; }
if want boot && [ ! -x "$SRC/venv/bin/firmtool" ]; then
	python3 -m venv "$SRC/venv"
	"$SRC/venv/bin/pip" -q install "pycryptodome==$PYCRYPTODOME_VERSION" \
		"git+$FIRMTOOL_REPO@$FIRMTOOL_COMMIT"
fi
echo "sources ready in $SRC"
