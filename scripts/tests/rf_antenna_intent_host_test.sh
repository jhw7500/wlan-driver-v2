#!/bin/bash
# Build and run the production RF_ANTENNA response handler natively (#133).
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${SOURCE_ROOT:-"$HERE/../.."}
ROOT=$(cd "$ROOT" && pwd)
OUT=$(mktemp -d) || exit 1
trap 'rm -rf "$OUT"' EXIT

CFLAGS="-std=gnu11 -O0 -g -ffunction-sections -fdata-sections -DSTA_SUPPORT -DUAP_SUPPORT -DSD9098 -DPCIE9098 -I$ROOT/mlan"
PROD_WARNINGS="-Wno-pointer-to-int-cast -Wno-address-of-packed-member"
TEST_WARNINGS="-Wall -Wextra -Werror -Wno-unused-parameter"

cc $CFLAGS $PROD_WARNINGS -c "$ROOT/mlan/mlan_cmdevt.c" -o "$OUT/mlan_cmdevt.o"
cc $CFLAGS $TEST_WARNINGS -c "$HERE/rf_antenna_intent_host_test.c" \
	-o "$OUT/rf_antenna_intent_host_test.o"
cc -Wl,--gc-sections -o "$OUT/rf_antenna_intent_host_test" \
	"$OUT/rf_antenna_intent_host_test.o" "$OUT/mlan_cmdevt.o"

"$OUT/rf_antenna_intent_host_test"
