#!/bin/bash
# Run wlan_init_priv_fw()'s secondary-interface lock handling natively (#132).
# The production functions are extracted verbatim from mlan/mlan_init.c.
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${SOURCE_ROOT:-"$HERE/../.."}
ROOT=$(cd "$ROOT" && pwd)
OUT=$(mktemp -d) || exit 1
trap 'rm -rf "$OUT"' EXIT

python3 - "$ROOT/mlan" "$OUT/extracted.c" <<'PY'
import re
import sys
from pathlib import Path

mlan = Path(sys.argv[1])

def function(path, name):
    source = (mlan / path).read_text()
    masked = re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
                    lambda m: " " * len(m.group()), source, flags=re.S)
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

functions = (
    ("mlan_init.c", "wlan_init_priv_lock_list"),
    ("mlan_init.c", "wlan_free_lock_list"),
    ("mlan_init.c", "wlan_init_priv_fw"),
    ("mlan_init.c", "wlan_init_interface"),
    ("mlan_init.c", "wlan_init_fw_complete"),
    ("mlan_init.c", "wlan_get_hw_spec_complete"),
    ("mlan_shim.c", "mlan_shutdown_fw"),
    ("mlan_shim.c", "mlan_unregister"),
)
Path(sys.argv[2]).write_text("".join(function(p, n) for p, n in functions))
PY

# mlan_main_process() drops wlan_get_hw_spec_complete()'s return value and
# would go on to walk every interface's queues in the same iteration. It is
# too large to run here, so check its structure: the call must be followed
# by a NotReady break. This is a structural [change] check, not a behaviour
# test.
structure_rc=0
python3 - "$ROOT/mlan/mlan_shim.c" <<'PY' || structure_rc=1
import re
import sys
from pathlib import Path

source = Path(sys.argv[1]).read_text()
start = re.search(r"(?m)^mlan_status mlan_main_process\(", source)
end = source.find("\n}\n", start.start()) if start else -1
if not start or end < 0:
    raise SystemExit("production function not found: mlan_main_process")
body = re.sub(r"/\*.*?\*/|//[^\n]*", " ", source[start.start():end], flags=re.S)
body = re.sub(r"\s+", " ", body)
name = "main_process stops the iteration after a failed hw spec completion"
pattern = (r"wlan_get_hw_spec_complete\(pmadapter\); if \(pmadapter->hw_status"
           r" == WlanHardwareStatusNotReady\) break;")
if re.search(pattern, body):
    print("PASS priv-lock [change]: " + name)
else:
    print("FAIL priv-lock [change]: " + name)
    raise SystemExit(1)
PY

CFLAGS="-std=gnu11 -O0 -g -DSTA_SUPPORT -DUAP_SUPPORT -DSD9098 -DPCIE9098 -I$ROOT/mlan -I$OUT"
WARNINGS="-Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare -Wno-pointer-to-int-cast"

cc $CFLAGS $WARNINGS "$HERE/priv_lock_init_host_test.c" \
	-o "$OUT/priv_lock_init_host_test"
"$OUT/priv_lock_init_host_test"
exit "$structure_rc"
