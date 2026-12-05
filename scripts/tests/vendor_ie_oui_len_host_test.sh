#!/bin/bash
# Run the vendor element handling of eleven functions outside the scan parsers
# natively and check that none of them reads the OUI, the OUI type or a byte
# behind them out of a vendor element that is too short to hold it (#147).  The
# functions are copied verbatim out of mlan/ and mlinux/.  An argument selects
# one scenario by name.
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${SOURCE_ROOT:-"$HERE/../.."}
ROOT=$(cd "$ROOT" && pwd)
OUT=$(mktemp -d) || exit 1
trap 'rm -rf "$OUT"' EXIT

# Copy the one definition of a function, from the line that names it to the
# closing brace in the first column.  A prototype is passed over.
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

for fn in wlan_check_sta_vendor_ies wlan_is_wmm_ie_present \
	wlan_get_multi_ap_ie; do
	extract_function "$ROOT/mlan/mlan_misc.c" "$fn"
done
extract_function "$ROOT/mlan/mlan_sta_rx.c" wlan_process_tdls_action_frame
for fn in woal_find_wpa_ies woal_set_wmm_ies; do
	extract_function "$ROOT/mlinux/moal_uap_cfg80211.c" "$fn"
done
for fn in woal_cfg80211_assoc_ies_cfg woal_find_wps_ie_in_probereq; do
	extract_function "$ROOT/mlinux/moal_sta_cfg80211.c" "$fn"
done
for fn in woal_get_specific_ie woal_filter_beacon_ies \
	woal_is_selected_registrar_on; do
	extract_function "$ROOT/mlinux/moal_cfg80211.c" "$fn"
done

# The switches of the product build that the copied functions test.
CFLAGS="-std=gnu11 -O0 -g -DMLAN_64BIT -DSTA_SUPPORT -DUAP_SUPPORT -DWIFI_DIRECT_SUPPORT -DSD9098 -DPCIE9098 -I$OUT"
WARNINGS="-Wall -Wextra -Werror -Wno-unused-parameter"
# Exact-size buffers under the address sanitizer. Leak checking is off: the
# subject here is reads, and the leak checker cannot start in every sandbox.
ASAN="-fsanitize=address -fno-omit-frame-pointer -DVENDOR_IE_TEST_NO_GUARD"

# The two layers cannot share a translation unit: mlan redefines memcmp() with
# four arguments, the mlinux functions call the one with three.
for layer in mlan moal; do
	inc=$layer
	[ "$layer" = moal ] && inc=mlinux
	cc $CFLAGS -I"$ROOT/$inc" $WARNINGS \
		"$HERE/vendor_ie_oui_len_${layer}_host_test.c" \
		-o "$OUT/$layer-guard"
	cc $CFLAGS -I"$ROOT/$inc" $WARNINGS $ASAN \
		"$HERE/vendor_ie_oui_len_${layer}_host_test.c" \
		-o "$OUT/$layer-asan"
done

# A scenario is named after its function, which tells the layer.
case "${1-}" in
"") layers="mlan moal" ;;
wlan_*) layers=mlan ;;
woal_*) layers=moal ;;
*)
	echo "unknown scenario: $1" >&2
	exit 2
	;;
esac

status=0
for layer in $layers; do
	guard_rc=0
	"$OUT/$layer-guard" "$@" || guard_rc=$?
	echo "vendor-ie $layer guard build: exit $guard_rc"
	[ "$guard_rc" -eq 0 ] || status=1

	asan_rc=0
	ASAN_OPTIONS=detect_leaks=0 "$OUT/$layer-asan" "$@" || asan_rc=$?
	echo "vendor-ie $layer address sanitizer build: exit $asan_rc"
	[ "$asan_rc" -eq 0 ] || status=1
done

exit "$status"
