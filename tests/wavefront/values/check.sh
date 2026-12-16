#!/usr/bin/env sh
# usage: tests/wavefront/values/check.sh BUSTER_WF_CC [CLANG]
# Value fixtures (#4961): each unit's functions, built by the wavefront production driver and by clang and linked
# with the same clang-built harness, must print the same values. For tiles.c, dense.c, pp_tmpl.c and two_phase.c
# every tile target from 16 to 80 must give the default target's object.
set -eu
cc="$1"; clang="${2:-clang}"
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
bad=0
for unit in literals cond holes tiles dense pp_tmpl two_phase; do
    "$clang" -w -c "$here/$unit.c" -o "$out/$unit-clang.o"
    "$clang" -w -c "$here/${unit}_main.c" -o "$out/$unit-main.o"
    "$clang" "$out/$unit-main.o" "$out/$unit-clang.o" -o "$out/$unit-clang"
    "$out/$unit-clang" > "$out/$unit-clang.txt"
    "$cc" -c -w "$here/$unit.c" -o "$out/$unit-wf.o"
    "$clang" "$out/$unit-main.o" "$out/$unit-wf.o" -o "$out/$unit-wf"
    if ! "$out/$unit-wf" > "$out/$unit-wf.txt"; then echo "$unit: the wavefront build exited non-zero"; bad=$((bad + 1)); continue; fi
    if ! cmp -s "$out/$unit-clang.txt" "$out/$unit-wf.txt"; then
        echo "$unit: values differ from clang's (clang <, wavefront >):"
        diff "$out/$unit-clang.txt" "$out/$unit-wf.txt" | head -20 || true
        bad=$((bad + 1))
    fi
done
targets=0
t=16
while [ "$t" -le 80 ]; do
    for unit in tiles dense pp_tmpl two_phase; do
        "$cc" --tile-target "$t" -c -w "$here/$unit.c" -o "$out/$unit-$t.o"
        if ! cmp -s "$out/$unit-$t.o" "$out/$unit-wf.o"; then echo "$unit.c: tile target $t gives another object"; targets=$((targets + 1)); fi
    done
    t=$((t + 1))
done
echo "value fixtures: $bad of 7 units differ from clang; $targets of 260 tile builds differ from the default"
[ "$bad" -eq 0 ] && [ "$targets" -eq 0 ]
