#!/bin/bash
# Receive an HE operation element of a TDLS setup frame with
# wlan_process_tdls_action_frame() of mlan/mlan_sta_rx.c and build the TDLS
# config link command with wlan_cmd_tdls_oper() of mlan/mlan_sta_cmd.c,
# natively, and check that the receive leaves the frame as it was and that the
# HE operation TLV declares the bytes it holds (#156).  Both functions are
# copied verbatim out of the source files.  An argument selects one scenario
# by name.
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${SOURCE_ROOT:-"$HERE/../.."}
ROOT=$(cd "$ROOT" && pwd)
OUT=$(mktemp -d) || exit 1
trap 'rm -rf "$OUT"' EXIT

# Copy the one definition of a function, from the line that names it to the
# closing brace in the first column.  A prototype is passed over.  The same
# helper as in tdls_elem_bounds_host_test.sh.
extract_function() {
	local source=$1 name=$2
	awk -v name="$name" '
		!copy && /^[A-Za-z_]/ && $0 ~ ("[ *]" name "\\(") {
			copy = 1; body = ""; braced = 0
		}
		copy {
			body = body $0 "\n"
			if (index($0, "{")) braced = 1
			if (!braced && $0 ~ /;[ \t]*$/) { copy = 0; next }
			if ($0 ~ /^}/) { printf "%s", body; found++; copy = 0 }
		}
		END { exit found == 1 ? 0 : 3 }
	' "$source" > "$OUT/$name.inc" || {
		echo "$name: not exactly one definition in $source" >&2
		exit 3
	}
}

extract_function "$ROOT/mlan/mlan_sta_rx.c" wlan_process_tdls_action_frame
extract_function "$ROOT/mlan/mlan_sta_cmd.c" wlan_cmd_tdls_oper

# The switches of the product build that the copied functions test, as in
# tdls_elem_bounds_host_test.sh.
CFLAGS="-std=gnu11 -O0 -g -DMLAN_64BIT -DSTA_SUPPORT -DUAP_SUPPORT -DWIFI_DIRECT_SUPPORT -DSD9098 -DPCIE9098 -I$OUT -I$ROOT/mlan"
WARNINGS="-Wall -Wextra -Werror -Wno-unused-parameter"
# Under the address sanitizer, so that a read or write outside the frame or
# the command buffer stops the test.  Leak checking is off, as in
# tdls_elem_bounds_host_test.sh.
cc $CFLAGS $WARNINGS -fsanitize=address -fno-omit-frame-pointer \
	"$HERE/tdls_he_op_len_host_test.c" -o "$OUT/test"

rc=0
ASAN_OPTIONS=detect_leaks=0 "$OUT/test" "$@" || rc=$?
echo "tdls-he-op host test: exit $rc"
exit "$rc"
