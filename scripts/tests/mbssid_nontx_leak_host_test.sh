#!/bin/bash
# Run the Multiple BSSID parser of mlan/mlan_scan.c natively and check that a
# rejected non-transmitted BSSID profile releases its beacon buffer (#141).
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${SOURCE_ROOT:-"$HERE/../.."}
ROOT=$(cd "$ROOT" && pwd)
OUT=$(mktemp -d) || exit 1
trap 'rm -rf "$OUT"' EXIT

# MLAN_64BIT as in the product's 64-bit build. Without it t_ptr is 32 bits wide
# and -Werror rejects the pointer casts in wlan_ret_802_11_scan_store_beacon().
CFLAGS="-std=gnu11 -O0 -g -ffunction-sections -fdata-sections -DMLAN_64BIT -DSTA_SUPPORT -DUAP_SUPPORT -DSD9098 -DPCIE9098 -I$ROOT/mlan"
WARNINGS="-Wall -Wextra -Werror -Wno-unused-parameter"

# The test includes mlan_scan.c, so one compile covers both. --gc-sections
# drops the production functions that the test does not reach.
cc $CFLAGS $WARNINGS -Wl,--gc-sections \
	"$HERE/mbssid_nontx_leak_host_test.c" \
	-o "$OUT/mbssid_nontx_leak_host_test"

"$OUT/mbssid_nontx_leak_host_test"
