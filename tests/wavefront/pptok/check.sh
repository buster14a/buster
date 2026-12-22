#!/usr/bin/env sh
# usage: tests/wavefront/pptok/check.sh BUSTER_WF_CC [CLANG]
# Preprocessing tokens in every place a macro can put them (#5895): tools/wavefront/wf_pptok.c, built here, compiles
# each spelling in each place with buster-wf-cc and compares the refusal or the value with expected.tsv, which clang and
# gcc wrote. known.tsv lists the cells known to be wrong, by issue, with their wrong answer; a new one fails, and so does
# a listed one that is right or wrong in another way. CLANG only builds the tool. To add a spelling or a place, edit the
# tool's tables and write the answers again:
#   wf_pptok --refresh clang gcc tests/wavefront/pptok/expected.tsv
set -eu
cc="$1"; clang="${2:-clang}"
here=$(cd "$(dirname "$0")" && pwd)
cc="$(cd "$(dirname "$cc")" && pwd)/$(basename "$cc")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"$clang" -std=c17 -O2 -Wall -Wextra -Werror "$here/../../../tools/wavefront/wf_pptok.c" -o "$out/wf_pptok"
"$out/wf_pptok" --self-test
"$out/wf_pptok" --check "$cc" "$here/expected.tsv" "$here/known.tsv"
