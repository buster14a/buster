#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Hosted-only campaign policy, evidence and subprocess fixtures. No compiler, benchmark host or network is used.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
cd -- "$root"
temporary=$(mktemp -d)
trap 'rm -rf -- "$temporary"' EXIT
for variant in optimized sanitize; do
    flags=(-std=c17 -Wall -Wextra -Werror -fno-strict-aliasing -Isrc)
    if [ "$variant" = optimized ]; then
        flags+=(-O2)
    else
        flags+=(-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all)
    fi
    "${CC:-cc}" "${flags[@]}" -pthread tools/ci/campaign.c -o "$temporary/campaign-$variant"
    "${CC:-cc}" "${flags[@]}" tests/ci/campaign.c -o "$temporary/cli-$variant"
    "${CC:-cc}" "${flags[@]}" -pthread tests/ci/campaign-process.c -o "$temporary/process-$variant"
    ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1}" UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1}" \
        timeout --kill-after=5s 60s "$temporary/process-$variant"
    ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1}" UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1}" \
        timeout --kill-after=5s 60s "$temporary/cli-$variant" "$temporary/campaign-$variant"
done
