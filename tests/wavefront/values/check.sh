#!/usr/bin/env sh
# usage: tests/wavefront/values/check.sh BUSTER_WF_CC [CLANG]
# Value fixtures (#4961): each unit's functions, built by the wavefront production driver and by clang and linked
# with the same clang-built harness, must print the same values. For tiles.c, dense.c, pp_tmpl.c, two_phase.c,
# unity.c, zero_fill.c, counter_if.c, counter_args.c, splice_skip.c, splice_token.c (LF and CRLF), t1l_pp.c and
# hide_chain.c every tile target from 16 to 80 must give the default target's object. unity.c links only if the
# functions nothing names are left out, and its two `used` functions must be in the object. elide.c is checked at
# every tile target too, and each case of elide_refuse.c must be refused within 10 seconds with clang's diagnostic, as
# clang refuses it (#5375).
# A unit named X_crlf is X.c with CR LF line ends, written with its X*.h headers to the scratch directory; it uses
# X_main.c.
# Each one-line unit in the refusal list subscripts a string literal in a constant expression in a way the engine
# does not fold (#5343), and must fail with a diagnostic instead of compiling.
set -eu
cc="$1"; clang="${2:-clang}"
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
units="literals cond holes tiles dense pp_tmpl two_phase unity wide zero_fill counter_if counter_args splice_skip splice_skip_crlf str_subscript splice_token splice_token_crlf t1l_pp hide_chain elide"
tiled="tiles dense pp_tmpl two_phase unity zero_fill counter_if counter_args splice_skip splice_skip_crlf splice_token splice_token_crlf t1l_pp hide_chain elide"
src() { case "$1" in *_crlf) echo "$out/$1.c" ;; *) echo "$here/$1.c" ;; esac; }
crlf() { awk '{ printf "%s\r\n", $0 }' "$1" > "$2"; }
for unit in $units; do
    case "$unit" in
        *_crlf)
            crlf "$here/${unit%_crlf}.c" "$out/$unit.c"
            for h in "$here/${unit%_crlf}"*.h; do [ -e "$h" ] && crlf "$h" "$out/$(basename "$h")"; done
            ;;
    esac
done
bad=0
count=0
for unit in $units; do
    count=$((count + 1))
    "$clang" -w -c "$(src "$unit")" -o "$out/$unit-clang.o"
    "$clang" -w -c "$here/${unit%_crlf}_main.c" -o "$out/$unit-main.o"
    "$clang" -pthread "$out/$unit-main.o" "$out/$unit-clang.o" -o "$out/$unit-clang"
    "$out/$unit-clang" > "$out/$unit-clang.txt"
    "$cc" -c -w "$(src "$unit")" -o "$out/$unit-wf.o"
    "$clang" -pthread "$out/$unit-main.o" "$out/$unit-wf.o" -o "$out/$unit-wf"
    if ! "$out/$unit-wf" > "$out/$unit-wf.txt"; then echo "$unit: the wavefront build exited non-zero"; bad=$((bad + 1)); continue; fi
    if ! cmp -s "$out/$unit-clang.txt" "$out/$unit-wf.txt"; then
        echo "$unit: values differ from clang's (clang <, wavefront >):"
        diff "$out/$unit-clang.txt" "$out/$unit-wf.txt" | head -20 || true
        bad=$((bad + 1))
    fi
done
if command -v nm > /dev/null 2>&1; then
    for kept in un_b_kept un_b_kept_decl; do
        if ! nm "$out/unity-wf.o" | grep -q " t $kept\$"; then echo "unity: $kept is marked used, and the object lacks it"; bad=$((bad + 1)); fi
    done
fi
refused=0
nrefuse=0
while IFS= read -r body; do
    nrefuse=$((nrefuse + 1))
    printf '%s\n' "$body" > "$out/refuse.c"
    if "$cc" -c -w "$out/refuse.c" -o "$out/refuse.o" > "$out/refuse.txt" 2>&1; then
        echo "refusal $nrefuse compiled, and must fail: $body"
    elif ! grep -q 'string literal' "$out/refuse.txt"; then
        echo "refusal $nrefuse failed without the string literal diagnostic: $body"
        cat "$out/refuse.txt"
    else
        refused=$((refused + 1))
    fi
done <<'UNITS'
int x = "abc"[4];
int x = "abc"[-1];
int x[] = { 1, "7"[2] };
int x = L"ab"[3];
int x = "ab" "c"[4];
int x = u"\u00e9"[0];
int x = L"\x100"[0];
int x = "ab"["c"[0]];
void f(void) { switch (0) { case "abc"[9]: break; } }
UNITS
if [ "$refused" -ne "$nrefuse" ]; then bad=$((bad + 1)); fi
refuse_bad=0
refuse_cases=9
case_n=1
while [ "$case_n" -le "$refuse_cases" ]; do
    if "$clang" -w -c -DCASE="$case_n" "$here/elide_refuse.c" -o "$out/refuse.o" 2> /dev/null; then
        echo "elide_refuse.c case $case_n: clang accepts it"
        refuse_bad=$((refuse_bad + 1))
    fi
    status=0
    timeout 10 "$cc" -c -w -DCASE="$case_n" "$here/elide_refuse.c" -o "$out/refuse.o" 2> "$out/refuse.txt" || status=$?
    if [ "$status" -eq 0 ] || [ "$status" -eq 124 ] || ! grep -q "initializer for aggregate with no elements requires explicit braces" "$out/refuse.txt"; then
        echo "elide_refuse.c case $case_n: not refused with the diagnostic (exit $status)"
        refuse_bad=$((refuse_bad + 1))
    fi
    case_n=$((case_n + 1))
done
targets=0
builds=0
t=16
while [ "$t" -le 80 ]; do
    for unit in $tiled; do
        builds=$((builds + 1))
        "$cc" --tile-target "$t" -c -w "$(src "$unit")" -o "$out/$unit-$t.o"
        if ! cmp -s "$out/$unit-$t.o" "$out/$unit-wf.o"; then echo "$unit.c: tile target $t gives another object"; targets=$((targets + 1)); fi
    done
    t=$((t + 1))
done
echo "value fixtures: $bad of $count units differ from clang or compile a refusal ($refused of $nrefuse refused); $refuse_bad of $refuse_cases elide_refuse.c cases fail; $targets of $builds tile builds differ from the default"
[ "$bad" -eq 0 ] && [ "$refuse_bad" -eq 0 ] && [ "$targets" -eq 0 ]
