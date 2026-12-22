#!/usr/bin/env sh
# usage: tests/wavefront/attributes/check.sh BUSTER_WF_CC [CLANG]
# Attributes that change linkage, layout or the calling convention (#5572); the value fixtures attr_cleanup.c and
# attr_init.c (tests/wavefront/values) run the rest:
#  1. linkage.c's weak, visibility and ifunc symbols per readelf (name, binding, visibility, defined or not, IFUNC)
#     equal clang's, and the program linked -no-pie with linkage_main.c (which overrides the weak definitions) prints
#     clang's values;
#  2. sections.c adds clang's sections (name, type and flags of each .init_array/.fini_array[.N], named section and
#     its .rela);
#  3. alias.c's objects declared with `alias` (#5855) have clang's symbols (and sizes), and the program linked with
#     alias_main.c, compiled by either compiler, prints clang's values; compiled in one batch with units that use the
#     same names without an alias, or share the preamble that declares one, each object equals the unit's alone;
#  4. each refused unit fails with a diagnostic naming the attribute and leaves no object.
set -eu
cc="$1"; clang="${2:-clang}"
here=$(cd "$(dirname "$0")" && pwd)
cc="$(cd "$(dirname "$cc")" && pwd)/$(basename "$cc")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
bad=0
fail() { echo "FAIL: $*"; bad=$((bad + 1)); }
syms() { readelf -sW "$1" | awk 'NR > 3 && $5 != "LOCAL" && $8 != "" { print $4 == "IFUNC" ? "IFUNC" : "-", $5, $6, ($7 == "UND" ? "UND" : "DEF"), $8 }' | sort; }
secs() { readelf -SW "$1" | sed -n 's/^ *\[ *[0-9]*\] //p' | awk '$1 ~ /init_array|fini_array|^as_|^\.relaas_|^\.(bss|rodata)\.as_/ { f = ""; for (i = 7; i <= NF - 3; i++) f = f $i; print $1, $2, f }' | sort; }
"$clang" -std=c17 -c "$here/linkage.c" -o "$out/clang.o"
"$cc" -c "$here/linkage.c" -o "$out/wf.o"
if [ "$(syms "$out/wf.o")" != "$(syms "$out/clang.o")" ]; then
    fail "linkage.c: symbols differ from clang's"
    syms "$out/clang.o" > "$out/a"; syms "$out/wf.o" > "$out/b"; diff "$out/a" "$out/b" || true
fi
"$clang" -std=c17 -c "$here/linkage_main.c" -o "$out/main.o"
"$clang" -no-pie "$out/main.o" "$out/clang.o" -o "$out/clang"
if ! "$clang" -no-pie "$out/main.o" "$out/wf.o" -o "$out/wf" 2> "$out/err"; then
    fail "linkage.c: the wavefront object doesn't link: $(head -1 "$out/err")"
elif [ "$("$out/wf")" != "$("$out/clang")" ]; then
    fail "linkage.c: the program prints $("$out/wf"), clang's $("$out/clang")"
fi
"$clang" -std=c17 -c "$here/sections.c" -o "$out/clang.o"
"$cc" -c "$here/sections.c" -o "$out/wf.o"
if [ "$(secs "$out/wf.o")" != "$(secs "$out/clang.o")" ]; then
    fail "sections.c: added sections differ from clang's"
    secs "$out/clang.o" > "$out/a"; secs "$out/wf.o" > "$out/b"; diff "$out/a" "$out/b" || true
fi
objs() { readelf -sW "$1" | awk 'NR > 3 && $5 != "LOCAL" && $8 != "" && $4 != "FUNC" { print $3, $4, $5, $6, ($7 == "UND" ? "UND" : "DEF"), $8 }' | sort; }
for u in alias alias_main; do
    "$clang" -std=c17 -c "$here/$u.c" -o "$out/$u.clang.o"
    "$cc" -c "$here/$u.c" -o "$out/$u.wf.o"
done
if [ "$(objs "$out/alias.wf.o")" != "$(objs "$out/alias.clang.o")" ]; then
    fail "alias.c: symbols differ from clang's"
    objs "$out/alias.clang.o" > "$out/a"; objs "$out/alias.wf.o" > "$out/b"; diff "$out/a" "$out/b" || true
fi
"$clang" -no-pie "$out/alias.clang.o" "$out/alias_main.clang.o" -o "$out/clang"
"$out/clang" > "$out/want"
for pair in "wf wf" "wf clang" "clang wf"; do
    if ! "$clang" -no-pie "$out/alias.${pair% *}.o" "$out/alias_main.${pair#* }.o" -o "$out/wf" 2> "$out/err"; then
        fail "alias.c ($pair): doesn't link: $(head -1 "$out/err")"
    elif ! "$out/wf" > "$out/got" || ! cmp -s "$out/want" "$out/got"; then
        fail "alias.c ($pair): the program's values differ from clang's"
        diff "$out/want" "$out/got" || true
    fi
done
# A batch: aliases in a unit and in a shared preamble (big enough to pool), then the same names without them.
mkdir "$out/one" "$out/batch"
{
    i=0
    while [ "$i" -lt 200 ]; do echo "typedef struct ah_$i { int a, b[$((i + 1))]; } ah_$i;"; i=$((i + 1)); done
} > "$out/ah_plain.h"
{
    cat "$out/ah_plain.h"
    echo 'extern int ah_b __attribute__((alias("ah_a"))); extern int ah_c __attribute__((weak, alias("ah_a")));'
} > "$out/ah_alias.h"
for i in 1 2 3; do
    printf '#include "ah_alias.h"\nstatic int ah_a = %d;\nint ah_f%d(void) { ah_b += 1; return ah_a; }\nint *ah_p%d = &ah_b;\n' "$i" "$i" "$i" > "$out/ah_$i.c"
    printf '#include "ah_plain.h"\nextern int ah_a;\nint ah_b = %d;\nextern int ah_c;\nint ah_g%d(void) { return ah_a + ah_b + ah_c; }\n' "$i" "$i" > "$out/an_$i.c"
done
units="ah_1.c an_1.c ah_2.c ah_3.c an_2.c an_3.c"
if ! (cd "$out" && for u in $units; do "$cc" -c "$u" -o "one/${u%.c}.o" || exit 1; done); then
    fail "alias batch: a unit alone does not compile"
fi
for flags in "" "--no-preamble-pool"; do
    # shellcheck disable=SC2046,SC2086
    if ! (cd "$out/batch" && rm -f ./*.o && "$cc" $flags -c --preamble-stats $(for u in $units; do printf '../%s ' "$u"; done) > ../err 2>&1); then
        fail "alias batch ($flags) failed: $(head -1 "$out/err")"
    fi
    for u in $units; do
        cmp -s "$out/one/${u%.c}.o" "$out/batch/${u%.c}.o" || fail "alias batch ($flags): $u differs from the unit compiled alone"
    done
done
if readelf -sW "$out/batch/an_1.o" | awk '$8 == "ah_c" && $7 != "UND" { x = 1 } END { exit !x }'; then
    fail "alias batch: an_1.c has the alias of the unit before it"
fi
n=0
while IFS= read -r body; do
    n=$((n + 1))
    printf '%b\n' "$body" > "$out/refuse.c"
    rm -f "$out/refuse.o"
    if "$cc" -c "$out/refuse.c" -o "$out/refuse.o" > "$out/err" 2>&1; then
        fail "refused unit $n compiled: $body"
    elif ! grep -q 'attribute\|alias\|ifunc\|weak\|cleanup' "$out/err" || [ -e "$out/refuse.o" ]; then
        fail "refused unit $n failed without its diagnostic or left an object: $body"
    fi
done <<'UNITS'
__attribute__((ms_abi)) int ar_ms(int a, int b);\nint ar_call(void) { return ar_ms(1, 2); }
int ar_vc(double a) __attribute__((vectorcall));
typedef float ar_sf __attribute__((mode(SF)));
typedef double ar_v __attribute__((mode(V2SI)));
int ar_mv __attribute__((mode(QI)));
typedef float ar_fm __attribute__((mode(DI)));
__attribute__((section("ar_text"))) int ar_fn(void) { return 1; }
__attribute__((section(".text.ar_hot"))) int ar_hot(void) { return 1; }
static int ar_ws __attribute__((weak));\nint *ar_p(void) { return &ar_ws; }
int ar_if(void) __attribute__((ifunc("ar_missing")));
void ar_f(int *p);\nint ar_g(void) { static int s __attribute__((cleanup(ar_f))) = 1; return s; }
void ar_f(int *p);\nint ar_g(int n) { int t = 0; for (int i __attribute__((cleanup(ar_f))) = 0; i < n; i++) t += i; return t; }
void ar_f(int *p);\nint ar_g(void *l) { int x __attribute__((cleanup(ar_f))) = 1; goto *l; }
int ar_tc(void) __attribute__((target_clones("avx2", "default")));
__attribute__((naked)) void ar_naked(void) {}
__attribute__((visibility("public"))) int ar_vis;
__attribute__((section(5))) int ar_sn;
extern int ar_a;\nextern int ar_b __attribute__((alias("ar_a")));\nint ar_g(void) { return ar_b; }
extern int ar_b __attribute__((alias("ar_missing")));
int ar_a = 1;\nint ar_b __attribute__((alias("ar_a")));
int ar_a = 1;\nextern int ar_b __attribute__((alias("ar_a"))) = 2;
int ar_a = 1;\nextern int ar_b __attribute__((alias("ar_a")));\nint ar_b = 2;
int ar_a, ar_c;\nextern int ar_b __attribute__((alias("ar_a")));\nextern int ar_b __attribute__((alias("ar_c")));
extern int ar_b __attribute__((alias("ar_c")));\nextern int ar_c __attribute__((alias("ar_b")));
int ar_f(void) { return 1; }\nextern int ar_b __attribute__((alias("ar_f")));
int ar_f(void) { return 1; }\nextern int (*ar_b)(void) __attribute__((alias("ar_f")));
__thread int ar_a;\nextern int ar_b __attribute__((alias("ar_a")));
int ar_a;\nextern __thread int ar_b __attribute__((alias("ar_a")));
int ar_a __asm__("ar_z") = 1;\nextern int ar_b __attribute__((alias("ar_a")));
UNITS
echo "attribute fixtures: $bad failures (linkage.c, sections.c and alias.c against clang, $n refused units)"
[ "$bad" -eq 0 ]
