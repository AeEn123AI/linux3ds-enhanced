#!/bin/sh
# Host unit tests for the ctr-xbridge core (no X needed).
set -e
D=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d)
cc -std=gnu11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -o "$T/test_xb" "$D/test_xb.c" "$D/xb_core.c"
"$T/test_xb"
rm -rf "$T"
