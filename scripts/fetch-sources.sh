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
set -euo pipefail
. "$(dirname "$0")/env.sh"

LINUX_3DS_REPO=https://github.com/Peugeot205GTI/linux-3DS.git
LINUX_3DS_COMMIT=bea91bcc5b67151eb439b31a73f53083dcd72c2b	# "nintendo3ds: fix KTR clock"
LINUX_3DS_BASE=8d3ae59288f1e7d58d76558a6ee96d533bc5019f	# v7.2 it is based on
STABLE_REPO=https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git
STABLE_TAG=v7.3.7
FLL_REPO=https://github.com/Peugeot205GTI/firm_linux_loader.git
FLL_COMMIT=e5046868faf125bd1580ca1f24b63b823c5dd9ed
A9FW_REPO=https://github.com/Peugeot205GTI/arm9linuxfw.git
A9FW_COMMIT=95474297b6df406889bdf6cde02cba1024cb3ce3
BUILDROOT_TAG=2026.11
GIT=(git -c user.name=linux3ds-wifi -c user.email=linux3ds-wifi@localhost)

mkdir -p "$SRC"
if [ ! -d "$KSRC/.git" ]; then
	git clone --depth 150 --single-branch "$LINUX_3DS_REPO" "$KSRC"
	git -C "$KSRC" fetch --depth 1 "$STABLE_REPO" tag "$STABLE_TAG"
	git -C "$KSRC" checkout -q -b 3ds-7.3 "$STABLE_TAG"
	for c in $(git -C "$KSRC" rev-list --reverse --no-merges "$LINUX_3DS_BASE..$LINUX_3DS_COMMIT"); do
		"${GIT[@]}" -C "$KSRC" cherry-pick -x "$c" >/dev/null
	done
	"${GIT[@]}" -C "$KSRC" am -q "$REPO"/patches/linux/*.patch
fi
for spec in "fll $FLL_REPO $FLL_COMMIT firm_linux_loader" "a9fw $A9FW_REPO $A9FW_COMMIT arm9linuxfw"; do
	set -- $spec
	if [ ! -d "$SRC/$1/.git" ]; then
		git clone -q --recursive "$2" "$SRC/$1"
		git -C "$SRC/$1" checkout -q -b linux3ds-wifi "$3"
		"${GIT[@]}" -C "$SRC/$1" am -q "$REPO"/patches/"$4"/*.patch
	fi
done
[ -d "$SRC/buildroot" ] || git clone -q --depth 1 -b "$BUILDROOT_TAG" \
	https://gitlab.com/buildroot.org/buildroot.git "$SRC/buildroot"
if [ ! -x "$SRC/venv/bin/firmtool" ]; then
	python3 -m venv "$SRC/venv"
	"$SRC/venv/bin/pip" -q install git+https://github.com/TuxSH/firmtool.git
fi
echo "sources ready in $SRC"
