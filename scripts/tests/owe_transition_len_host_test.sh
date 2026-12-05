#!/bin/bash
# Run the OWE transition element handling of the two scan parsers in
# mlan/mlan_scan.c natively and check that a short element does not make them
# read beyond it (#143).  An argument selects one scenario by name.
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
# drops the production functions that the test does not reach. -no-pie: as a
# position-independent executable, the sanitizer build was seen to report a
# frame in wlan_interpret_bss_desc_with_ie() with the line number of a function
# that the link had dropped.
LINK="-no-pie -Wl,--gc-sections"
cc $CFLAGS $WARNINGS $LINK \
	"$HERE/owe_transition_len_host_test.c" \
	-o "$OUT/guard"
# Exact-size buffers under the address sanitizer. Leak checking is off: the
# subject here is reads, and the leak checker cannot start in every sandbox.
cc $CFLAGS $WARNINGS -fsanitize=address -fno-omit-frame-pointer \
	-DOWE_TEST_NO_GUARD $LINK \
	"$HERE/owe_transition_len_host_test.c" \
	-o "$OUT/asan"

status=0
guard_rc=0
"$OUT/guard" "$@" || guard_rc=$?
echo "owe-len guard build: exit $guard_rc"
[ "$guard_rc" -eq 0 ] || status=1

asan_rc=0
ASAN_OPTIONS=detect_leaks=0 "$OUT/asan" "$@" || asan_rc=$?
echo "owe-len address sanitizer build: exit $asan_rc"
[ "$asan_rc" -eq 0 ] || status=1

exit "$status"
