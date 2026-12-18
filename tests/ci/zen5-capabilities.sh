#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
source="$root/tools/ci/zen5-capabilities.c"
flags=(-std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -I"$root/src" -march=x86-64 -mtune=generic)

# The synthetic CPUID/XCR0 readers exist in this test build alone. No target executable is compiled or executed.
cc "${flags[@]}" -DBUSTER_ZEN5_CAPABILITIES_TEST "$source" -o "$scratch/fixtures"
"$scratch/fixtures"
cc "${flags[@]}" "$source" -o "$scratch/probe"

status=0
"$scratch/probe" > "$scratch/host.tsv" || status=$?
case "$status" in
    0) ! grep -q $'\tno$' "$scratch/host.tsv" ;;
    1) grep -q $'\tno$' "$scratch/host.tsv" ;;
    *) printf 'zen5-capabilities: generic probe failed with status %s\n' "$status" >&2; exit 1 ;;
esac
test "$(wc -l < "$scratch/host.tsv")" -eq 71
! grep -Ev $'^[a-z0-9./-]+\t(yes|no)$' "$scratch/host.tsv" | grep -q .
printf 'zen5-capabilities: generic CPU/OS probe completed (eligibility status %s)\n' "$status"

# An environment variable or an option must not turn a deployed verifier into the synthetic fixture executable.
host_status=$status
status=0
BUSTER_ZEN5_CAPABILITIES_TEST=1 "$scratch/probe" > "$scratch/environment.tsv" || status=$?
test "$status" -eq "$host_status"
cmp "$scratch/host.tsv" "$scratch/environment.tsv"
status=0
BUSTER_ZEN5_CAPABILITIES_TEST=1 "$scratch/probe" --self-test > "$scratch/options.log" 2>&1 || status=$?
test "$status" -eq 2
grep -q '^usage: zen5-capabilities' "$scratch/options.log"

# Catch accidental builds with the target the probe is supposed to guard, even when the compiling cc defaults change.
if cc "${flags[@]}" -mavx2 "$source" -o "$scratch/unsafe" > "$scratch/unsafe.log" 2>&1; then
    echo 'zen5-capabilities: an AVX-targeted admission probe compiled unexpectedly' >&2
    exit 1
fi
grep -q 'compile zen5-capabilities with the generic' "$scratch/unsafe.log"
echo 'zen5-capabilities: production options and generic-build guards passed'
