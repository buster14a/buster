#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# A one-item draw on an already qualified CPU, through the real kernel evidence producer (tools/ci/vector-kernels.sh)
# and the real verdict (tools/ci/vector-draw.sh): a stand-in compiler whose test-x86-encoder passes, then reports a
# difference and fails, then crashes. Only the passing run may record the item's kernels, and only it passes the verdict.
set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
export BUSTER_HOST_ARCH=vector BUSTER_VECTOR_CONFIGURATIONS=none BUSTER_VECTOR_ITEMS=n1 BUSTER_SANITIZER_OPTIMIZATION=3
export GITHUB_RUN_ATTEMPT=1 GITHUB_RUN_ID=1 GITHUB_REPOSITORY=buster14a/buster RUNNER_TEMP="$work"
unset GITHUB_STEP_SUMMARY BUSTER_DRAW_ROW
export BUSTER_COMPILER="$work/compiler"
cat > "$BUSTER_COMPILER" << 'SH'
#!/usr/bin/env bash
[ "$#" -eq 1 ] && [ "$1" = test-x86-encoder ] || { echo "stand-in compiler: unexpected arguments: $*" >&2; exit 2; }
echo 'templates against the builder: 32768 entries and their marked copies, 0 differ'
case "${BUSTER_TEST_VECTOR_SEED:?}" in
    control) exit 0 ;;
    mismatch) echo 'random digest in 64-bit mode: 0x0123456789abcdef (not the recorded one)'; exit 1 ;;
    crash) kill -SEGV "$$" ;;
esac
exit 2
SH
chmod +x "$BUSTER_COMPILER"
digest=$(sha256sum "$BUSTER_COMPILER" | cut -d ' ' -f 1)
records="$work/records"
prefix="$records/vector-O3-1"
draw="$prefix-evidence-n1"
mkdir -p "$draw" "$prefix-assign-1-n1x1" "$prefix-rest-collect-1" "$work/bin"
printf 'request\tstatus\tremaining\treset\tendpoint\n' > "$prefix-rest-collect-1/assign.tsv"
# The verdict's quota sample is optional. Keep this fixture entirely offline.
printf '#!/bin/sh\nexit 1\n' > "$work/bin/gh"
chmod +x "$work/bin/gh"
export PATH="$work/bin:$PATH"
for seed in control mismatch crash; do
    printf 'level\t1\ncandidate\t1\ndecision\ttook n1\nprobe\tqualified\ncpu\tfixture\n' > "$draw/record"
    printf 'suite\tpassed\nitem\tn1\nconfiguration\tnone\nshard\t1\nproduct\tbuilt %s\n' "$digest" >> "$draw/record"
    status=0
    BUSTER_TEST_VECTOR_SEED=$seed bash tools/ci/vector-kernels.sh "$draw" > "$work/kernels.log" 2>&1 || status=$?
    result=0
    bash tools/ci/vector-draw.sh verdict "$records" > "$work/verdict.log" 2>&1 || result=$?
    if [ "$seed" = control ]; then
        [ "$status" = 0 ] && [ "$result" = 0 ] && grep -Fxq $'kernels\ttest-x86-encoder: passed' "$draw/record" ||
            { cat "$work/kernels.log" "$work/verdict.log"; exit 1; }
    else
        [ "$status" = 1 ] && [ "$result" = 1 ] &&
            grep -Fq 'test-x86-encoder failed on this CPU' "$work/kernels.log" &&
            ! grep -q '^kernels' "$draw/record" &&
            grep -Fq 'Item(s) n1 have no single passing' "$work/verdict.log" ||
            { cat "$work/kernels.log" "$work/verdict.log"; exit 1; }
        printf 'A %s in the kernels'"'"' test failed assigned item n1.\n' "$seed"
    fi
done
