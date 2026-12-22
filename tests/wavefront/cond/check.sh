#!/usr/bin/env sh
# usage: tests/wavefront/cond/check.sh BUSTER_WF_CC [CLANG]
# Conditional-inclusion structure per physical file (#5294, C17 6.10.1):
#  1. each malformed unit fails under clang and under buster-wf-cc, which names the error and writes no object:
#     #endif/#else/#elif without #if, a file that ends inside a conditional (active or skipped), #else or #elif after
#     #else (taken, skipped, and nested in a skipped group), and the same per header: a header may not close, or
#     leave open, a level its includer opened; a guarded header is checked on its first, full, entry, also when its
#     guard is predefined so that only the skip sees it; the repeated #else 63, 64, 69 and 99 levels into a skip, at and past
#     the skip's 64-bit mask; a guarded header left open, included twice, alone and in a batch;
#  2. a batch stops at its malformed unit, after valid units that recorded headers;
#  3. good.c's valid conditionals (chains, nested skipped groups, guarded, dispatch and balanced headers included
#     several times) and good_deep.c's (100 levels in a skip, 60 live) give clang's symbols, alone and in a batch;
#  4. good_skip.c's groups hold comments, quotes, splices and digraphs around the directives that a skip must see or
#     pass over, each group behind 0 to 63 bytes of text, so that every construct crosses a 64-byte block (#5264);
#  5. good_long.c's skipped groups hold 600,000 directives inside one comment, and 300,000 lines `#/**/define`, within
#     a time that only a skip that looks back over the same text again and again exceeds.
# The deep units (gen/) are written here at run time.
set -eu
cc="$1"; clang="${2:-clang}"
here=$(cd "$(dirname "$0")" && pwd)
cc="$(cd "$(dirname "$cc")" && pwd)/$(basename "$cc")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
bad=0
fail() { echo "FAIL: $*"; bad=$((bad + 1)); }

# unit|extra option|buster-wf-cc's message
cases='endif_without_if.c||#endif without #if
else_without_if.c||#else without #if
elif_without_if.c||#elif without #if
open_active.c||unterminated conditional directive
open_skipped.c||unterminated conditional directive
open_after_chain.c||unterminated conditional directive
elif_after_else.c||#elif after #else
else_after_else.c||#else after #else
else_after_else_taken.c||#else after #else
elif_after_else_skipped.c||#elif after #else
nested_else_after_else.c||#else after #else
nested_elif_after_else.c||#elif after #else
nested_else_after_taken.c||#else after #else
hdr_endif.c||#endif without #if
hdr_else.c||#else without #if
hdr_elif.c||#elif without #if
hdr_open.c||unterminated conditional directive
hdr_open_skipped.c||unterminated conditional directive
hdr_guard_extra.c||#endif without #if
hdr_guard_else.c||#else after #else
hdr_guard_else.c|-DPREDEF_H|#else after #else
gen/deep63_else_after_else.c||#else after #else
gen/deep64_else_after_else.c||#else after #else
gen/deep69_else_after_else.c||#else after #else
gen/deep99_elif_after_else.c||#elif after #else
hdr_open_twice.c||unterminated conditional directive'
# gen/deepN_*.c: #if 0, then N nested #if 1, the repeated directives N levels into the skip, and the #endifs.
mkdir "$out/gen"
deep()
{
    {
        echo '#if 0'
        i=0; while [ "$i" -lt "$2" ]; do echo '#if 1'; i=$((i + 1)); done
        printf '%s\n' "$3"
        i=0; while [ "$i" -lt "$2" ]; do echo '#endif'; i=$((i + 1)); done
        echo '#endif'
        echo 'int x;'
    } > "$out/gen/$1"
}
deep deep63_else_after_else.c 63 "#else
#else"
deep deep64_else_after_else.c 64 "#else
#else"
deep deep69_else_after_else.c 69 "#else
#else"
deep deep99_elif_after_else.c 99 "#elif 1
#else
#elif 0"
# gen/good_deep.c: 100 levels in a skip with #elif and #else at each, beside 60 live levels, alternately
# #if 0/#elif 1 and #ifdef/#else, each live level defining a symbol.
{
    echo '#if 0'
    i=0; while [ "$i" -lt 100 ]; do printf '#if A%d\n#elif B%d\n#else\n' "$i" "$i"; i=$((i + 1)); done
    i=0; while [ "$i" -lt 100 ]; do echo '#endif'; i=$((i + 1)); done
    echo '#elif 1'
    i=0
    while [ "$i" -lt 60 ]; do
        if [ $((i % 2)) -eq 0 ]; then
            printf '#if 0\nint deep_dead_%d;\n#elif 1\nint deep_live_%d;\n' "$i" "$i"
        else
            printf '#ifdef NOT_DEFINED_%d\nint deep_dead_%d;\n#else\nint deep_live_%d;\n' "$i" "$i" "$i"
        fi
        i=$((i + 1))
    done
    i=59
    while [ "$i" -ge 0 ]; do
        if [ $((i % 2)) -eq 0 ]; then printf '#else\nint deep_never_%d;\n#endif\n' "$i"; else echo '#endif'; fi
        i=$((i - 1))
    done
    printf '#else\nint never;\n#endif\nint good_deep;\n'
} > "$out/gen/good_deep.c"
# gen/good_skip.c: per shift, a comment holding directives; "/*" in a literal, behind // and behind an apostrophe;
# directives behind comments; /*/ and */*; spliced comment delimiters; a digraph; a comment behind a quoted quote; a
# spliced //; // , a literal and a directive continued onto a directive. gen/good_skip_crlf.c ends its lines in CR LF.
{
    pad=''
    i=0
    while [ "$i" -lt 64 ]; do
        printf '#if 0\n%s /* text\n#endif\n#else\n * text */\n#else\nint skip_a_%d;\n#endif\n' "$pad" "$i"
        printf '#if 0\n%s "/*"\n#else\nint skip_b_%d;\n#endif\n' "$pad" "$i"
        printf '#if 0\n%s // text /* text\n#else\nint skip_c_%d;\n#endif\n' "$pad" "$i"
        printf "#if 0\n%s it's /* text\n#else\nint skip_d_%d;\n#endif\n" "$pad" "$i"
        printf '#if 0\n%s\n/* text */ #if 1\n/* text */ /**/ #endif\n  /* two\nlines */ # else\nint skip_e_%d;\n#endif\n' "$pad" "$i"
        printf '#if 0\n%s /*/ #endif\n#else\n*/ /**//* #else\n#endif\n*/\n#else\nint skip_f_%d;\n#endif\n' "$pad" "$i"
        printf '#if 0\n%s /\\\n* text\n#endif\n*\\\n/\n#else\nint skip_g_%d;\n#endif\n' "$pad" "$i"
        printf '#if 0\n%s\n%%: else\nint skip_h_%d;\n#endif\n' "$pad" "$i"
        printf "#if 0\n%s '\"' /* text\n#endif\n*/\n#else\nint skip_i_%d;\n#endif\n" "$pad" "$i"
        printf '#if 0\n%s /\\\n/ text /* text\n#else\nint skip_j_%d;\n#endif\n' "$pad" "$i"
        printf '#if 0\n%s // text \\\n#endif\n#else\nint skip_k_%d;\n#endif\n' "$pad" "$i"
        printf '#if 0\n%s "text \\\n#endif"\n"text \\\n/* text"\n#else\nint skip_l_%d;\n#endif\n' "$pad" "$i"
        printf '#if 0\n%s\n#define A 1 \\\n#endif\n#else\nint skip_m_%d;\n#endif\n' "$pad" "$i"
        pad="x$pad"
        i=$((i + 1))
    done
} > "$out/gen/good_skip.c"
sed 's/$/\r/' "$out/gen/good_skip.c" > "$out/gen/good_skip_crlf.c"
awk 'BEGIN {
    print "#if 0\n/* commented-out code:"
    for (i = 0; i < 300000; i++) print "#if defined(A)\nint a = 1; // text\n#endif"
    print "*/\n#else\nint long_a;\n#endif\n#if 0"
    for (i = 0; i < 300000; i++) print "#/**/define A"
    print "#else\nint long_b;\n#endif"
}' > "$out/gen/good_long.c"
unit_path() { case "$1" in gen/*) echo "$out/$1" ;; *) echo "$here/$1" ;; esac; }

n=0
printf '%s\n' "$cases" > "$out/cases"
while IFS='|' read -r unit opt msg; do
    n=$((n + 1))
    set -- -c "$(unit_path "$unit")"
    if [ -n "$opt" ]; then set -- "$@" "$opt"; fi
    if "$clang" -std=c17 "$@" -o "$out/clang.o" > /dev/null 2>&1; then
        fail "clang accepted $unit $opt (the case is not malformed)"
    fi
    rm -f "$out/wf.o"
    if "$cc" "$@" -o "$out/wf.o" > "$out/err" 2>&1; then
        fail "buster-wf-cc accepted $unit $opt"
    elif ! grep -qF -- "$msg" "$out/err"; then
        fail "buster-wf-cc rejected $unit $opt without '$msg': $(head -1 "$out/err")"
    elif [ -e "$out/wf.o" ]; then
        fail "buster-wf-cc wrote an object for $unit $opt"
    fi
done < "$out/cases"

# The header left open, in a batch, where headers are recorded and replayed.
if (cd "$out" && "$cc" -c "$here/good.c" "$here/hdr_open_twice.c") > "$out/err" 2>&1; then
    fail "a batch with hdr_open_twice.c succeeded"
elif ! grep -q 'hdr_open_twice.c.*unterminated conditional directive\|open_guarded.h.*unterminated conditional directive' "$out/err"; then
    fail "a batch with hdr_open_twice.c failed without naming it: $(head -1 "$out/err")"
elif [ -e "$out/hdr_open_twice.o" ]; then
    fail "a batch wrote an object for hdr_open_twice.c"
fi

symbols() { nm "$1" | awk '{print $NF}' | sort | tr '\n' ' '; }
for unit in good_deep good_skip good_skip_crlf good_long; do
    "$clang" -std=c17 -w -c "$out/gen/$unit.c" -o "$out/$unit-clang.o"
    if ! timeout 10 "$cc" -c "$out/gen/$unit.c" -o "$out/$unit-wf.o" 2> "$out/err"; then
        fail "$unit.c (or over 10 s): $(head -1 "$out/err")"
    elif [ "$(symbols "$out/$unit-wf.o")" != "$(symbols "$out/$unit-clang.o")" ]; then
        fail "$unit.c: symbols differ from clang's"
    fi
done
"$clang" -std=c17 -c "$here/good.c" -o "$out/good-clang.o"
want=$(symbols "$out/good-clang.o")
mkdir "$out/alone" "$out/batch" "$out/stop"
(cd "$out/alone" && "$cc" -c "$here/good.c")
got=$(symbols "$out/alone/good.o")
if [ "$got" != "$want" ]; then fail "good.c alone: '$got', clang '$want'"; fi
# good.c twice and hdr_guard_extra.c after it: the second good.c replays its headers.
cp "$here/good.c" "$out/batch/again.c"
(cd "$out/batch" && "$cc" -c "-I$here" "$here/good.c" again.c)
for o in good again; do
    got=$(symbols "$out/batch/$o.o")
    if [ "$got" != "$want" ]; then fail "good.c in a batch ($o.o): '$got', clang '$want'"; fi
done
if (cd "$out/stop" && "$cc" -c "$here/good.c" "$here/hdr_guard_extra.c" "$here/good.c") > "$out/err" 2>&1; then
    fail "a batch with hdr_guard_extra.c succeeded"
elif ! grep -q 'hdr_guard_extra.c.*#endif without #if' "$out/err"; then
    fail "a batch with hdr_guard_extra.c failed without naming it: $(head -1 "$out/err")"
fi
echo "cond fixtures: $bad failures ($n malformed units, good.c alone and in batches)"
[ "$bad" -eq 0 ]
