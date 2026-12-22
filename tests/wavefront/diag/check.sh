#!/usr/bin/env sh
# usage: tests/wavefront/diag/check.sh BUSTER_WF_CC [CLANG] [REPORT]
# C17 diagnostic pairs (#5636): each shard directory holds a manifest.tsv and units, one -bad unit with one
# constraint violation and one minimally changed -ok control per id; check_pairs.c (built here) compiles each unit
# alone, compile-only, with clang -std=c17 -pedantic-errors and with buster-wf-cc -std=c17, and judges the diagnostic,
# the driver's refusal or compile and the location separately. The shard's digests, clang passing every pair at the
# manifest's lines and the checker's self-test are required; buster-wf-cc's results are advisory (printed, and in
# REPORT, a TSV of every run) until every pair passes.
set -eu
cc="$1"; clang="${2:-clang}"; report="${3:-}"
here=$(cd "$(dirname "$0")" && pwd)
cc="$(cd "$(dirname "$cc")" && pwd)/$(basename "$cc")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"$clang" -std=c17 -O2 -Wall -Wextra -Werror "$here/check_pairs.c" -o "$out/check_pairs"
echo "reference: $("$clang" --version | head -n 1)"
mkdir "$out/c17-diag-01"
if [ -n "$report" ]; then
    "$out/check_pairs" "$here/c17-diag-01" "$out/c17-diag-01" "$clang" "$cc" "$report"
else
    "$out/check_pairs" "$here/c17-diag-01" "$out/c17-diag-01" "$clang" "$cc"
fi
# Required diagnostics (#5564): one-line units buster-wf-cc must refuse with its message, and valid neighbours.
sh "$here/required.sh" "$cc" "$clang"
# Tokens a reader could step over (#5836).
sh "$here/tokens.sh" "$cc" "$clang"
