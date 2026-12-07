#!/bin/bash
# Runs inside ci/Dockerfile.debian: one QEMU test against the build outputs
# that ci/build-linux.sh qemu left in /work/out.
#   usage: ci/qemu-test.sh main|browser|xfce|icewm
set -euo pipefail
export SRC=/work/src OUT=/work/out
cd /repo
# artifacts do not keep the exec bit
if [ -f "$OUT/hostapd-test/hostapd" ]; then chmod +x "$OUT/hostapd-test/hostapd"; fi
case "${1:?main|browser|xfce|icewm}" in
	main)    test/qemu/run-test.sh ;;
	browser) test/qemu/run-browser-test.sh ;;
	xfce|icewm) test/qemu/run-desktop-test.sh "$1" ;;
	*) echo "unknown test $1" >&2; exit 2 ;;
esac
