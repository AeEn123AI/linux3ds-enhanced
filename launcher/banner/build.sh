#!/bin/sh
# Regenerate launcher/assets/banner.cgfx, the 3D HOME Menu banner (spinning Tux),
# from tux-durmieu.glb. See README.md in this directory.
#
#   launcher/banner/build.sh             rebuild and update launcher/assets/banner.cgfx
#   launcher/banner/build.sh --check     rebuild in a temp dir; fail if it differs from the committed file
#   launcher/banner/build.sh --preview   also render preview.gif / preview-frames.png here
#
# Needs git, and podman or docker: the Python steps run in a digest-pinned
# python:3.12 image with requirements.txt. BANNER_NATIVE=1 uses the current
# python3 instead (3.12+ with requirements.txt installed; CI runs it that way
# inside the same image). pycgfx (github.com/skyfloogle/pycgfx, MIT) is
# fetched at a pinned commit.
set -eu
PYCGFX_COMMIT=6c2e0cd53a5f4c3265b9aa9a1f30806f8291116e
PY_IMAGE=docker.io/library/python:3.12-slim-bookworm@sha256:44cf1793efa7c7a476bb0f2cff81443f4a072c90c1cb127e2924933daa3e8c64
HERE=$(cd "$(dirname "$0")" && pwd)
ASSET=$HERE/../assets/banner.cgfx
MODE=update PREVIEW=0
for a in "$@"; do
	case $a in
	--check) MODE=check ;;
	--preview) PREVIEW=1 ;;
	*) echo "usage: $0 [--check] [--preview]" >&2; exit 2 ;;
	esac
done

steps() {
	python3 "$HERE/tux_scene.py" "$HERE/tux-durmieu.glb" "$W/out"
	python3 "$HERE/banner3d/build_cgfx.py" "$W/pycgfx" "$W/out/banner.glb" "$W/out/banner-config.json" "$W/out/banner.cgfx"
	python3 "$HERE/banner3d/cgfx_check.py" "$W/out/banner.cgfx" --quiet
	if [ "$PREVIEW" = 1 ]; then
		python3 "$HERE/banner3d/preview.py" "$W/out/banner.cgfx" "$W/out" --frames 36 --tag preview
	fi
}

if [ -n "${BANNER_IN_CONTAINER:-}" ]; then   # second half, inside the image
	W=$BANNER_WORK
	pip install -q --no-cache-dir --disable-pip-version-check --no-deps --target /tmp/py -r "$HERE/requirements.txt"
	export PYTHONPATH=/tmp/py
	steps
	exit 0
fi

W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
git init -q "$W/pycgfx"
git -C "$W/pycgfx" fetch -q --depth 1 https://github.com/skyfloogle/pycgfx.git "$PYCGFX_COMMIT"
git -C "$W/pycgfx" checkout -q FETCH_HEAD
[ "$(git -C "$W/pycgfx" rev-parse HEAD)" = "$PYCGFX_COMMIT" ] || { echo "pycgfx: not $PYCGFX_COMMIT" >&2; exit 1; }
mkdir -p "$W/out"

if [ "${BANNER_NATIVE:-0}" = 1 ]; then
	steps
else
	ENGINE=$(command -v podman || command -v docker) || { echo "need podman or docker (or BANNER_NATIVE=1)" >&2; exit 1; }
	USERARG=; case $ENGINE in *docker) USERARG="--user $(id -u):$(id -g)" ;; esac
	# shellcheck disable=SC2086
	"$ENGINE" run --rm $USERARG -e HOME=/tmp -e BANNER_IN_CONTAINER=1 -e BANNER_WORK="$W" \
		-v "$HERE:$HERE:ro" -v "$W:$W" "$PY_IMAGE" sh "$HERE/build.sh" "$@"
fi
if [ "$PREVIEW" = 1 ]; then cp "$W/out/preview.gif" "$W/out/preview-frames.png" "$HERE/"; fi

if [ "$MODE" = check ]; then
	if cmp -s "$W/out/banner.cgfx" "$ASSET"; then
		echo "launcher/assets/banner.cgfx is up to date ($(wc -c < "$ASSET") bytes)"
	else
		echo "launcher/assets/banner.cgfx differs from what build.sh makes: run launcher/banner/build.sh" >&2
		exit 1
	fi
else
	cp "$W/out/banner.cgfx" "$ASSET"
	echo "wrote $ASSET ($(wc -c < "$ASSET") bytes)"
fi
