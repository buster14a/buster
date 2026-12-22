#!/usr/bin/env sh
# usage: tests/wavefront/attributes/check.sh BUSTER_WF_CC [CLANG [BUSTER_LD]]
# Attributes that change linkage, layout or the calling convention (#5572); the value fixtures attr_cleanup.c and
# attr_init.c (tests/wavefront/values) run the rest:
#  1. linkage.c's weak, visibility and ifunc symbols per readelf (name, binding, visibility, defined or not, IFUNC)
#     equal clang's, and the program linked -no-pie with linkage_main.c (which overrides the weak definitions) prints
#     clang's values;
#  2. sections.c adds clang's sections (name, type and flags of each .init_array/.fini_array[.N], named section and
#     its .rela);
#  3. fn_align.c's functions (#5861), linked with GNU ld and with BUSTER_LD when it is given, have clang's `__alignof__`
#     and results and stand at multiples of it; .text's own alignment is clang's, every tile target gives one object,
#     each function has one .eh_frame record of its address and size, and a batch's units keep their alignments apart;
#  4. each refused unit fails with a diagnostic naming the attribute and leaves no object.
set -eu
cc="$1"; clang="${2:-clang}"; ld="${3:-}"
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
text_align() { readelf -SW "$1" | sed -n 's/^ *\[ *[0-9]*\] //p' | awk '$1 == ".text" { print $NF }'; }
"$clang" -std=c17 -w -c "$here/fn_align.c" -o "$out/clang.o"
"$clang" -std=c17 -c "$here/fn_align_main.c" -o "$out/main.o"
"$clang" -no-pie "$out/main.o" "$out/clang.o" -o "$out/clang"
# Of an aligned function typedef clang -O0 reports the alignment and does not place the function by it, or drops both
# for one declared in a block; the engine keeps its 64.
"$out/clang" | sed 's/^\(fa_typedef\|fa_inner4\) [0-9]* [0-9]* /\1 64 0 /' > "$out/want"
"$cc" -c -w "$here/fn_align.c" -o "$out/fa.o"
if [ "$(text_align "$out/fa.o")" != "$(text_align "$out/clang.o")" ]; then
    fail "fn_align.c: .text is aligned to $(text_align "$out/fa.o"), clang's to $(text_align "$out/clang.o")"
fi
for t in 16 17 24 33 48 64 80 4096; do
    "$cc" --tile-target "$t" -c -w "$here/fn_align.c" -o "$out/tile.o"
    cmp -s "$out/tile.o" "$out/fa.o" || fail "fn_align.c: another object at tile target $t"
done
# No linker relaxes or reorders here, so a record's range is the symbol's address and size.
fdes() { readelf -wF "$1" 2> /dev/null | sed -n 's/.* FDE .* pc=0*\([0-9a-f]*\)\.\.0*\([0-9a-f]*\)$/\1 \2/p' | sort; }
fns() { readelf -sW "$1" | awk '$4 == "FUNC" && $8 ~ /^fa_/ { print $2, $3 }' | while read -r v s; do printf '%x %x\n' "$((0x$v))" "$((0x$v + s))"; done | sort; }
for link in bfd ${ld:+"$ld"}; do
    case "$link" in bfd) use="-fuse-ld=bfd" ;; *) use="--ld-path=$link" ;; esac
    if ! "$clang" "$use" -no-pie "$out/main.o" "$out/fa.o" -o "$out/fa" 2> "$out/err"; then
        fail "fn_align.c: $link doesn't link the wavefront object: $(head -1 "$out/err")"
        continue
    fi
    "$out/fa" > "$out/got" || fail "fn_align.c linked with $link exits $?"
    diff "$out/want" "$out/got" || fail "fn_align.c linked with $link prints other values than clang's"
    fdes "$out/fa" > "$out/a"; fns "$out/fa" > "$out/b"
    if [ ! -s "$out/b" ] || [ -n "$(comm -13 "$out/a" "$out/b")" ]; then
        fail "fn_align.c linked with $link: functions without an .eh_frame record of their range: $(comm -13 "$out/a" "$out/b" | tr '\n' ' ')"
    fi
done
# The header's 32 is raised to 512 by the first unit alone, whichever order the batch has.
printf '#include "fn_align.h"\nint fa_pad(int x) { return x; }\nFA_ALIGN(512) int fa_shared(int x) { return x; }\nint fa_a = __alignof__(fa_shared);\n' > "$out/raise.c"
printf '#include "fn_align.h"\nint fa_pad(int x) { return x; }\nint fa_shared(int x) { return x; }\nint fa_a = __alignof__(fa_shared);\n' > "$out/keep.c"
printf '#include "fn_align.h"\nint fa_pad(int x) { return x; }\n' > "$out/none.c"
mkdir "$out/alone" "$out/batch"
for u in raise keep none; do "$cc" -c "-I$here" "$out/$u.c" -o "$out/alone/$u.o"; done
for order in "raise keep none" "none raise keep" "keep raise none"; do
    (cd "$out/batch" && "$cc" -c "-I$here" $(for u in $order; do printf '%s/%s.c ' "$out" "$u"; done))
    for u in $order; do cmp -s "$out/batch/$u.o" "$out/alone/$u.o" || fail "$u.c: another object in the batch \"$order\""; done
done
if [ "$(text_align "$out/alone/raise.o") $(text_align "$out/alone/keep.o") $(text_align "$out/alone/none.o")" != "512 32 16" ]; then
    fail "raise.c, keep.c and none.c: .text isn't aligned to 512, 32 and 16"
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
int ar_p(void) { return 1; }\nint ar_late(void) { return 2; }\nint ar_late(void) __attribute__((aligned(256)));
int ar_p(void) { return 1; }\nint ar_t(void) { return 2; }\nint ar_al(void) __attribute__((alias("ar_t"), aligned(256)));
int ar_p(void) { return 1; }\nint ar_self(void) { int ar_self(void) __attribute__((aligned(256))); return 2; }
UNITS
echo "attribute fixtures: $bad failures (linkage.c, sections.c and fn_align.c against clang${ld:+, with buster-ld too}, $n refused units)"
[ "$bad" -eq 0 ]
