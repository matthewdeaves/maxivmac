#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Part of maxivmac (GPL v2, see LICENSE).
#
# The code health gate (`cmake --build <dir> --target health`, and CI):
#   1. clang-tidy, cppcheck and shellcheck, counts against a baseline
#      (tools/static-analysis.sh)
#   2. function limits, complexity 15 and 80 lines (tools/health.limits)
#   3. duplicated code, headers compared with sources (tools/health.clones.json)
# What is in the baselines may only shrink.  Needs the tools static-analysis.sh
# names, plus jscpd 5.4.  Exit: 0 fine, 1 something got worse, 2 tool missing.
#
#   tools/health.sh [--out DIR]
# LIZARD and JSCPD name the binaries; SA_BASELINE picks the findings baseline.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${PWD}/build/health"
if [ "${1:-}" = --out ]; then OUT="$2"; fi
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
LIZARD="${LIZARD:-lizard}"
JSCPD="${JSCPD:-jscpd}"
for tool in "$LIZARD" "$JSCPD"; do
    command -v "$tool" >/dev/null || { echo "ERROR: $tool not found" >&2; exit 2; }
done
# Debian 13 (CI, and containers) has older tools than the pinned ones.
if [ -z "${SA_BASELINE:-}" ] && grep -q '^13' /etc/debian_version 2>/dev/null; then
    export SA_BASELINE="$ROOT/tools/static-analysis.baseline.debian13"
fi
failed=0
cd "$ROOT"

tools/static-analysis.sh --out "$OUT/static-analysis" --steps "tidy cppcheck shell" --fast || failed=1

echo "== function limits"
"$LIZARD" src tools/ethhub -l cpp -x '*/libs/*' -x '*/stb_*' --csv >"$OUT/lizard.csv"
python3 -I tools/health_limits.py "$OUT/lizard.csv" tools/health.limits || failed=1

echo "== calls macOS lacks"
# The C sources are built as strict C11, where Apple's headers hide these.
if grep -nE 'MSG_(DONTWAIT|NOSIGNAL)|SOCK_(NONBLOCK|CLOEXEC)|accept4|pipe2' tools/*/*.c; then
    echo "not on macOS: set the flag with fcntl or setsockopt"
    failed=1
fi

echo "== one road to status 0"
# A bare exit(0) can call an unfinished script a success: use EndRun().
if grep -rnE 'exit\((0|kExitOk|EXIT_SUCCESS)\)' src --include='*.cpp' --exclude-dir=lib |
    grep -vE '^src/(core/end_run|debugger/dbg_client)\.cpp:|EndRun\('; then
    failed=1
fi

echo "== one road to guest memory for what only looks"
# get_vm_* reaches devices: a debugger read of the serial chip resets it (cpu/debug_read.h).
if grep -rnE 'get_vm_(byte|word|long)' src/debugger src/lang src/guest src/cpu/trap_tracer.cpp \
    src/cpu/disasm.cpp src/core/extfs_log.cpp; then
    failed=1
fi

echo "== duplicated code"
clones() {
    "$JSCPD" --format cpp --formats-exts "cpp:cpp,c,h" --ignore "**/libs/**,**/stb_*" \
        --baseline "$1" "${@:2}" src tools/ethhub
}
clones tools/health.clones.json --fail-on-new-clones --reporters console >"$OUT/clones.txt" || {
    echo "new duplicated code, see $OUT/clones.txt"
    failed=1
}
# A baseline entry that no longer exists must be removed, so it cannot come back.
cp tools/health.clones.json "$OUT/clones.now.json"
clones "$OUT/clones.now.json" --update-baseline --reporters silent >/dev/null
if ! cmp -s tools/health.clones.json "$OUT/clones.now.json"; then
    echo "tools/health.clones.json is out of date; if nothing is new above, copy"
    echo "$OUT/clones.now.json over it"
    failed=1
fi

if [ "$failed" = 0 ]; then echo "health: ok"; else echo "health: FAILED"; fi
exit "$failed"
