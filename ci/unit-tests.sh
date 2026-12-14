#!/bin/bash
# Host unit tests (no cross toolchains, no Nintendo data). Same list as the
# README "Tests" section minus the QEMU boots. Run from anywhere.
set -euo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT

echo "::group::agb_wrapper (synthetic AGB_FIRM wrappers vs Luma v13.3.3/v13.4/v13.5)"
python3 -m unittest discover -s agb_wrapper -v
echo "::endgroup::"

echo "::group::launcher core (ASan/UBSan)"
make -C launcher/tests clean test
echo "::endgroup::"

echo "::group::Alpine APK repo, ext4 image & TLS safety gate"
python3 test/test_apk_and_ext4.py -v
echo "::endgroup::"

echo "::group::ctr-osk / ctr-mouse (ASan/UBSan)"
make -C tools/ctr-osk clean test
make -C tools/ctr-osk clean
echo "::endgroup::"

echo "::group::ctr-xbridge core"
tools/ctr-xbridge/run-host-test.sh
echo "::endgroup::"

echo "::group::ar6014-fwextract (synthetic NCCH files)"
cc -std=gnu11 -O2 -Wall -Wextra -Werror -o "$T/ar6014-fwextract" tools/ar6014-fwextract/ar6014-fwextract.c
python3 tools/ar6014-fwextract/test_fwextract.py "$T/ar6014-fwextract"
echo "::endgroup::"

echo "::group::nsfb-linux surface (needs the NetSurf 3.10 source)"
# Same tarball + sha256 buildroot 2026.11 uses (package/netsurf/netsurf.hash)
NS_SHA256=495adf6b6614ce36fca6c605f7c321f9cb4a3df838043158122678ce2b3325b7
NS_TGZ=$T/netsurf-all-3.10.tar.gz
for url in https://download.netsurf-browser.org/netsurf/releases/source-full/netsurf-all-3.10.tar.gz \
           https://sources.buildroot.net/netsurf/netsurf-all-3.10.tar.gz; do
	curl -sSfL --retry 3 -o "$NS_TGZ" "$url" && break
done
echo "$NS_SHA256  $NS_TGZ" | sha256sum -c
mkdir -p "$T/ns" && tar xzf "$NS_TGZ" -C "$T/ns" --strip-components=1
tools/nsfb-linux/run-host-test.sh "$T/ns"
echo "::endgroup::"
echo "all host unit tests passed"
