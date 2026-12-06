#!/bin/bash
# Run the RSN and WPA element checks that the uAP beacon setup makes in
# mlinux/moal_uap_cfg80211.c natively and check that none of them reads a
# pairwise cipher suite past the element (#151).  The functions are copied
# verbatim out of the source file.  An argument selects one scenario by name.
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${SOURCE_ROOT:-"$HERE/../.."}
ROOT=$(cd "$ROOT" && pwd)
OUT=$(mktemp -d) || exit 1
trap 'rm -rf "$OUT"' EXIT

# Copy the one definition of a function, from the line that names it to the
# closing brace in the first column.  A prototype is passed over.  The same
# helper as in vendor_ie_oui_len_host_test.sh.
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

for fn in woal_check_rsn_ie woal_check_wpa_ie woal_find_wpa_ies; do
	extract_function "$ROOT/mlinux/moal_uap_cfg80211.c" "$fn"
done

# The switches of the product build that the copied functions test.
CFLAGS="-std=gnu11 -O0 -g -DMLAN_64BIT -DSTA_SUPPORT -DUAP_SUPPORT -DSD9098 -DPCIE9098 -I$OUT -I$ROOT/mlinux"
WARNINGS="-Wall -Wextra -Werror -Wno-unused-parameter"
cc $CFLAGS $WARNINGS "$HERE/uap_wpa_ie_bounds_host_test.c" -o "$OUT/guard"
# Exact-size buffers under the address sanitizer. Leak checking is off: the
# subject here is reads, and the leak checker cannot start in every sandbox.
cc $CFLAGS $WARNINGS -fsanitize=address -fno-omit-frame-pointer \
	-DUAP_WPA_TEST_NO_GUARD \
	"$HERE/uap_wpa_ie_bounds_host_test.c" -o "$OUT/asan"

status=0
guard_rc=0
"$OUT/guard" "$@" || guard_rc=$?
echo "uap-wpa guard build: exit $guard_rc"
[ "$guard_rc" -eq 0 ] || status=1

asan_rc=0
ASAN_OPTIONS=detect_leaks=0 "$OUT/asan" "$@" || asan_rc=$?
echo "uap-wpa address sanitizer build: exit $asan_rc"
[ "$asan_rc" -eq 0 ] || status=1

exit "$status"
