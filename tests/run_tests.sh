#!/bin/sh
# Run host unit tests for warmswitch (no console or devkit needed).
set -eu
cd "$(dirname "$0")/.."
OUT="${TMPDIR:-/tmp}/warmswitch-tests"
mkdir -p "$OUT"
cc -std=c11 -Wall -Wextra -Werror -O2 -Icommon tests/test_sys_gate.c common/sys_gate.c -o "$OUT/test_sys_gate"
"$OUT/test_sys_gate"
cc -std=c11 -Wall -Wextra -Werror -O2 -Itests/shim -Icommon tests/test_nl_presets.c -o "$OUT/test_nl_presets"
"$OUT/test_nl_presets"
cc -std=c11 -Wall -Wextra -Werror -O2 -Itests/shim -Icommon tests/test_tint_warmth.c common/tint_config.c -o "$OUT/test_tint_warmth"
"$OUT/test_tint_warmth"
cc -std=c11 -Wall -Wextra -Werror -O2 -Itests/shim -Icommon tests/test_uh_combo.c -o "$OUT/test_uh_combo"
"$OUT/test_uh_combo"
cc -std=c11 -Wall -Wextra -Werror -O2 -Icommon tests/test_overlay_mode.c -o "$OUT/test_overlay_mode"
"$OUT/test_overlay_mode"
