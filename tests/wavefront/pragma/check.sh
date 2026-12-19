#!/usr/bin/env sh
# usage: tests/wavefront/pragma/check.sh BUSTER_WF_CC [CLANG]
# Pragmas that change the object (#5303):
#  1. weak.c and visibility.c: #pragma weak, _Pragma("weak ..."), #pragma GCC visibility push/pop (hidden, protected,
#     internal, default; nested) before declarations and definitions give clang's symbols (binding, visibility,
#     defined or not) per readelf, and the program linked with each wavefront object prints clang's value;
#     visibility_negative.c checks that malformed or unknown visibility pragmas are ignored as clang ignores them,
#     leaving the stack and symbols unchanged, in #pragma and _Pragma forms;
#  2. each refused unit fails with a diagnostic and no object: #pragma weak after a declaration (where clang's result
#     depends on what it had emitted; a body's pragma is taken after the declarations that follow its function),
#     weak NAME = ALIAS, a weak static, _Pragma("weak ...") and _Pragma("GCC visibility ...") in an expression,
#     an unmatched GCC visibility pop, redefine_extname, ms_struct on, clang section, clang attribute.
set -eu
cc="$1"; clang="${2:-clang}"
here=$(cd "$(dirname "$0")" && pwd)
cc="$(cd "$(dirname "$cc")" && pwd)/$(basename "$cc")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
bad=0
fail() { echo "FAIL: $*"; bad=$((bad + 1)); }
syms() { readelf -sW "$1" | awk 'NR > 3 && $5 != "LOCAL" && $8 != "" { print $5, $6, ($7 == "UND" ? "UND" : "DEF"), $8 }' | sort; }
"$clang" -std=c17 -c "$here/weak.c" -o "$out/clang.o"
"$cc" -c "$here/weak.c" -o "$out/wf.o"
if [ "$(syms "$out/wf.o")" != "$(syms "$out/clang.o")" ]; then
    fail "weak.c: symbols differ from clang's"
    syms "$out/clang.o" > "$out/a"; syms "$out/wf.o" > "$out/b"; diff "$out/a" "$out/b" || true
fi
"$clang" -c "$here/weak_main.c" -o "$out/main.o"
"$clang" -no-pie "$out/main.o" "$out/clang.o" -o "$out/clang"
if ! "$clang" -no-pie "$out/main.o" "$out/wf.o" -o "$out/wf" 2> "$out/err"; then
    fail "weak.c: the wavefront object doesn't link: $(head -1 "$out/err")"
elif [ "$("$out/wf")" != "$("$out/clang")" ]; then
    fail "weak.c: the program prints $("$out/wf"), clang's $("$out/clang")"
fi
"$clang" -std=c17 -c "$here/visibility.c" -o "$out/clang.o"
"$cc" -c "$here/visibility.c" -o "$out/wf.o"
if [ "$(syms "$out/wf.o")" != "$(syms "$out/clang.o")" ]; then
    fail "visibility.c: symbols differ from clang's"
    syms "$out/clang.o" > "$out/a"; syms "$out/wf.o" > "$out/b"; diff "$out/a" "$out/b" || true
fi
"$clang" -std=c17 -c "$here/visibility_main.c" -o "$out/main.o"
"$clang" -no-pie "$out/main.o" "$out/clang.o" -o "$out/clang"
if ! "$clang" -no-pie "$out/main.o" "$out/wf.o" -o "$out/wf" 2> "$out/err"; then
    fail "visibility.c: the wavefront object doesn't link: $(head -1 "$out/err")"
elif [ "$("$out/wf")" != "$("$out/clang")" ]; then
    fail "visibility.c: the program prints $("$out/wf"), clang's $("$out/clang")"
fi
"$clang" -std=c17 -w -c "$here/visibility_negative.c" -o "$out/clang.o"
"$cc" -c "$here/visibility_negative.c" -o "$out/wf.o"
if [ "$(syms "$out/wf.o")" != "$(syms "$out/clang.o")" ]; then
    fail "visibility_negative.c: symbols differ from clang's"
    syms "$out/clang.o" > "$out/a"; syms "$out/wf.o" > "$out/b"; diff "$out/a" "$out/b" || true
fi
n=0
while IFS= read -r body; do
    n=$((n + 1))
    printf '%b\n' "$body" > "$out/refuse.c"
    rm -f "$out/refuse.o"
    if "$cc" -c "$out/refuse.c" -o "$out/refuse.o" > "$out/err" 2>&1; then
        fail "refused unit $n compiled: $body"
    elif ! grep -q 'pragma\|_Pragma' "$out/err" || [ -e "$out/refuse.o" ]; then
        fail "refused unit $n failed without its diagnostic or left an object: $body"
    fi
done <<'UNITS'
int pw_x = 3;\n#pragma weak pw_x
int pw_h(void);\n#pragma weak pw_h
int pw_z = 1;\n#pragma weak pw_alias = pw_z
#pragma weak pw_s\nstatic int pw_s(void) { return 1; }\nint pw_t(void) { return pw_s(); }
int pw_b(void) {\n#pragma weak pw_q\nreturn 0; }\nint pw_q(void);
int pw_e = 1 _Pragma("weak pw_r") + 2;
int pw_ve = 1 _Pragma("GCC visibility push(hidden)") + 2;
#pragma GCC visibility pop
#pragma redefine_extname pw_old pw_new\nint pw_old(void);
#pragma ms_struct on\nstruct pw_m { char c; int i : 3; };
#pragma clang section bss = "pw_bss"\nint pw_c;
#pragma clang attribute push (__attribute__((cold)), apply_to = function)\nvoid pw_f(void) {}\n#pragma clang attribute pop
UNITS
echo "pragma fixtures: $bad failures (weak.c, visibility.c and visibility_negative.c against clang, $n refused units)"
[ "$bad" -eq 0 ]
