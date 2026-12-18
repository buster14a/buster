#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# The drawn item's runtime evidence (#2033): host_isa.h takes the build's target, and the item's compiler runs its
# AVX-512 kernels on this CPU: test-link's checks of the link representation, whose programs' objects the vector import
# reads and whose names vector code hashes, which must pass. Appended to DRAW/record only after both pass; the test's output
# stays in DRAW/kernels.
set -euo pipefail
draw=${1:?expected draw directory}
[ $# -eq 1 ] || { echo 'usage: vector-kernels.sh DRAW' >&2; exit 2; }
mapfile -d '' -t host_flags < <(./build.sh print-host-flags)
test "${#host_flags[@]}" -gt 0
clang "${host_flags[@]}" -Isrc -E -include src/buster/compiler/host_isa.h -x c /dev/null -o /dev/null
status=0
"${BUSTER_COMPILER:?}" test-link > "$draw/kernels" 2>&1 || status=$?
cat -- "$draw/kernels"
if [ "$status" -ne 0 ]; then
    printf '::error title=Vector kernels::test-link failed on this CPU (status %s)\n' "$status" >&2
    exit 1
fi
{
    printf 'target\t%s\n' "${host_flags[*]}"
    printf 'host-vector\t1\n'
    printf 'kernels\ttest-link: passed\n'
} >> "$draw/record"
