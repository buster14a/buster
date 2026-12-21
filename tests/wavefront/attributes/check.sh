#!/usr/bin/env sh
# usage: tests/wavefront/attributes/check.sh BUSTER_WF_CC [CLANG]
# Attributes that change linkage, layout or the calling convention (#5572); the value fixtures attr_cleanup.c and
# attr_init.c (tests/wavefront/values) run the rest:
#  1. linkage.c's weak, visibility and ifunc symbols per readelf (name, binding, visibility, defined or not, IFUNC)
#     equal clang's, and the program linked -no-pie with linkage_main.c (which overrides the weak definitions) prints
#     clang's values;
#  2. sections.c adds clang's sections (name, type and flags of each .init_array/.fini_array[.N], named section and
#     its .rela; a function in a .text.* section stays in .text, so .text sections are not compared);
#  3. each refused unit fails with a diagnostic naming the attribute and leaves no object.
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
n=0
while IFS= read -r body; do
    n=$((n + 1))
    printf '%b\n' "$body" > "$out/refuse.c"
    rm -f "$out/refuse.o"
    if "$cc" -c "$out/refuse.c" -o "$out/refuse.o" > "$out/err" 2>&1; then
        fail "refused unit $n compiled: $body"
    elif ! grep -q 'attribute\|ifunc\|weak\|cleanup' "$out/err" || [ -e "$out/refuse.o" ]; then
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
static int ar_ws __attribute__((weak));\nint *ar_p(void) { return &ar_ws; }
int ar_if(void) __attribute__((ifunc("ar_missing")));
void ar_f(int *p);\nint ar_g(void) { static int s __attribute__((cleanup(ar_f))) = 1; return s; }
void ar_f(int *p);\nint ar_g(int n) { int t = 0; for (int i __attribute__((cleanup(ar_f))) = 0; i < n; i++) t += i; return t; }
void ar_f(int *p);\nint ar_g(void *l) { int x __attribute__((cleanup(ar_f))) = 1; goto *l; }
int ar_tc(void) __attribute__((target_clones("avx2", "default")));
__attribute__((naked)) void ar_naked(void) {}
__attribute__((visibility("public"))) int ar_vis;
__attribute__((constructor(70000))) void ar_prio(void) {}
UNITS
echo "attribute fixtures: $bad failures (linkage.c and sections.c against clang, $n refused units)"
[ "$bad" -eq 0 ]
