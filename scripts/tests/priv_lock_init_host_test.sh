#!/bin/bash
# Run wlan_init_priv_fw()'s secondary-interface lock handling natively (#132).
# The production functions are extracted verbatim from mlan/mlan_init.c.
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${SOURCE_ROOT:-"$HERE/../.."}
ROOT=$(cd "$ROOT" && pwd)
OUT=$(mktemp -d) || exit 1
trap 'rm -rf "$OUT"' EXIT

python3 - "$ROOT/mlan/mlan_init.c" "$OUT/extracted.c" <<'PY'
import re
import sys
from pathlib import Path

source = Path(sys.argv[1]).read_text()
masked = re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
                lambda m: " " * len(m.group()), source, flags=re.S)

def function(name):
    match = re.search(r"(?m)^(?:static )?(?:t_void|mlan_status)\s+" + name +
                      r"\([^;]*?\)\s*\{", source)
    if not match:
        raise SystemExit("production function not found: " + name)
    depth = 0
    for end in range(source.index("{", match.start()), len(source)):
        if masked[end] == "{":
            depth += 1
        elif masked[end] == "}":
            depth -= 1
            if not depth:
                return source[match.start():end + 1] + "\n"
    raise SystemExit("unterminated production function: " + name)

names = ("wlan_init_priv_lock_list", "wlan_free_lock_list", "wlan_init_priv_fw")
Path(sys.argv[2]).write_text("".join(function(n) for n in names))
PY

CFLAGS="-std=gnu11 -O0 -g -DSTA_SUPPORT -DUAP_SUPPORT -DSD9098 -DPCIE9098 -I$ROOT/mlan -I$OUT"
WARNINGS="-Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare"

cc $CFLAGS $WARNINGS "$HERE/priv_lock_init_host_test.c" \
	-o "$OUT/priv_lock_init_host_test"
"$OUT/priv_lock_init_host_test"
