#!/bin/bash
# Host side (GitHub runner): build ci/Dockerfile.debian and run a command in
# it with the repo at /repo and a work dir at /work.
#   usage: ci/run-in-debian.sh <workdir> <command> [args...]
# Passes SOURCE_DATE_EPOCH and JOBS through.
set -euo pipefail
WORK=$1; shift
REPO=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$WORK"
echo "::group::docker build ci/Dockerfile.debian"
docker build --progress=plain -t l3ds-debian --build-arg UID="$(id -u)" --build-arg GID="$(id -g)" \
	-f "$REPO/ci/Dockerfile.debian" "$REPO/ci"
echo "::endgroup::"
docker run --rm -v "$REPO:/repo" -v "$WORK:/work" -w /repo \
	-e HOME=/work/home -e SOURCE_DATE_EPOCH -e JOBS \
	l3ds-debian "$@"
