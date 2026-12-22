#!/usr/bin/env sh
# usage: tests/wavefront/diag/tokens.sh BUSTER_WF_CC [CLANG] (run by check.sh after the required diagnostics)
# Tokens that a reader could step over (#5836): each unit of tokens-bad.txt must be refused with exit 1, a message and no
# object, and each of tokens-ok.txt must compile. With CLANG, it must judge every unit the same way.
set -eu
cc="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
clang="${2:-}"
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
for kind in bad ok; do
    mkdir "$out/$kind"
    awk -F'|' -v dir="$out/$kind" '!/^#/ {
        unit = substr($0, length($1) + 2)
        gsub(/\\n/, "\n", unit)
        file = dir "/" $1 ".c"
        print unit > file
        close(file)
    }' "$here/tokens-$kind.txt"
done
cat > "$out/one.sh" <<'EOF'
unit="$1"; cc="$2"; clang="$3"
name=$(basename "$unit" .c)
kind=$(basename "$(dirname "$unit")")
base="${unit%.c}"
status=0
"$cc" -c "$unit" -o "$base.o" > "$base.txt" 2>&1 || status=$?
if [ "$kind" = bad ] && { [ "$status" -ne 1 ] || [ -e "$base.o" ] || ! grep -q '): .' "$base.txt"; }; then
    echo "FAIL: $name: not refused with a message (exit $status): $(cat "$unit" "$base.txt")"
elif [ "$kind" = ok ] && [ "$status" -ne 0 ]; then
    echo "FAIL: $name: the valid unit does not compile: $(cat "$unit" "$base.txt")"
fi
if [ -n "$clang" ]; then
    status=0
    "$clang" -std=gnu17 -w -fsyntax-only "$unit" > "$base-clang.txt" 2>&1 || status=1
    if { [ "$kind" = bad ] && [ "$status" -eq 0 ]; } || { [ "$kind" = ok ] && [ "$status" -ne 0 ]; }; then
        echo "FAIL: $name: clang disagrees that the unit is $kind: $(cat "$unit" "$base-clang.txt")"
    fi
fi
EOF
find "$out/bad" "$out/ok" -name '*.c' > "$out/units"
xargs -P "$(nproc)" -I{} sh "$out/one.sh" {} "$cc" "$clang" < "$out/units" > "$out/report"
cat "$out/report"
n_bad=$(find "$out/bad" -name '*.c' | wc -l)
n_ok=$(find "$out/ok" -name '*.c' | wc -l)
if [ -s "$out/report" ] || [ "$n_bad" -eq 0 ] || [ "$n_ok" -eq 0 ]; then
    echo "tokens: failures over $n_bad invalid and $n_ok valid units"
    exit 1
fi
echo "tokens: $n_bad invalid units refused with a message, $n_ok valid units compiled"
