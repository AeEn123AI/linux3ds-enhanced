#!/bin/bash
# Fail unless a release zip has exactly the file layout of v0.4.1
# (ci/layout-sd.txt, ci/layout-cia.txt).
#   usage: ci/check-layout.sh sd|cia <zip>
set -euo pipefail
D=$(cd "$(dirname "$0")" && pwd)
diff -u "$D/layout-$1.txt" <(unzip -Z1 "$2" | LC_ALL=C sort) && echo "layout ok: $(basename "$2")"
