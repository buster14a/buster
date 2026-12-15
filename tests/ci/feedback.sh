#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# tools/ci/feedback.sh's classification of a drawn item's suite (`run DIRECTORY full`), with a stand-in compiler whose
# runner prints each outcome's summary: passed, a product failure, an interrupted run, every command skipped, no
# summary, a timeout, a command that can't start, a missing executable, and a shard the costs' deal left empty, which
# passes only when the inventory has commands (#5156: shard 1 of three rows got none of the 25 headings).
set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
checks=0
fail() { echo "feedback fixture: $*" >&2; exit 1; }
pass() { checks=$((checks + 1)); }
cat > "$work/compiler" <<'COMPILER'
#!/usr/bin/env bash
set -euo pipefail
[[ "$1" == parallel ]]
cat > /dev/null
summary() { echo "parallel: $1 commands in 0.1 s, 0.1 s of CPU, at most 1 CPUs at once: $2"; }
case "$FIXTURE_RESULT" in
    passed) summary 4 '4 passed, 0 failed, 0 skipped, 0 not started' ;;
    product) echo 'feedback-case: diagnostic, seed 133'; summary 4 '0 passed, 1 failed, 0 skipped, 3 not started, stopped at the first failure (0 running commands stopped)'; exit 1 ;;
    incomplete) summary 4 '1 passed, 0 failed, 0 skipped, 3 not started'; exit 130 ;;
    skip) summary 4 '0 passed, 0 failed, 4 skipped, 0 not started' ;;
    no-summary) echo 'interrupted before a summary'; exit 1 ;;
    timeout) echo '::error title=Test the assembler::failed (timed out)'; summary 4 '0 passed, 1 failed, 0 skipped, 3 not started'; exit 1 ;;
    start-error) echo "::error title=Test the assembler::failed (can't start bash: unavailable)"; exit 1 ;;
    empty-shard) echo 'parallel: shard 1 of 4, 0 of 25 commands, at most 4 CPUs at once'; summary 0 '0 passed, 0 failed, 0 skipped, 0 not started' ;;
    empty-list) echo 'parallel: shard 1 of 4, 0 of 0 commands, at most 4 CPUs at once'; summary 0 '0 passed, 0 failed, 0 skipped, 0 not started' ;;
    empty-failed) echo 'parallel: shard 1 of 4, 0 of 25 commands, at most 4 CPUs at once'; summary 0 '0 passed, 0 failed, 0 skipped, 0 not started'; exit 1 ;;
esac
COMPILER
chmod +x "$work/compiler"
# The draw's probe (BUSTER_VECTOR_PROBE): a qualifying CPU's answers.
printf '#!/usr/bin/env bash\nprintf "x86-64-v4\\tyes\\navx512f\\tyes\\n"\n' > "$work/probe"
chmod +x "$work/probe"
export BUSTER_VECTOR_PROBE="$work/probe"
run()
{
    BUSTER_HOSTED_OFFLINE= BUSTER_FEEDBACK_HOSTED_TOOLS= BUSTER_PRODUCT= BUSTER_HOST_ARCH=vector BUSTER_SANITIZER=none \
        BUSTER_SANITIZER_OPTIMIZATION=3 bash tools/ci/feedback.sh run "$@"
}
for state in passed product incomplete skip no-summary timeout start-error empty-shard empty-list empty-failed; do
    status=0
    FIXTURE_RESULT=$state BUSTER_COMPILER="$work/compiler" run "$work/$state" full --jobs 1 --timeout 120 --shard 1/4 \
        > "$work/record.log" 2>&1 || status=$?
    case "$state" in
        passed | empty-shard) test "$status" = 0 || { cat "$work/record.log"; fail "$state failed"; }; expected=passed ;;
        product) test "$status" != 0; expected=product-failure ;;
        start-error) test "$status" != 0; expected=infrastructure-failure ;;
        *) test "$status" != 0 || fail "$state passed"; expected=incomplete ;;
    esac
    grep -Fq $'result\t'"$expected" "$work/$state/result.tsv" || { cat "$work/record.log"; fail "$state misclassified"; }
    bash -n "$work/$state/reproduce.sh" "$work/$state/command.sh" "$work/$state/environment.sh"
    grep -Fq -- '--timeout 120' "$work/$state/command.sh" || fail 'timeout missing from exact command'
    cmp -s tools/ci/correctness.tests "$work/$state/selected.tests" || fail 'the full profile is not the whole inventory'
    test -s "$work/$state/cpu.txt" && test -s "$work/$state/output.log"
    grep -qx $'status\t0' "$work/$state/probe.txt" || fail "the record lacks the probe's answers"
    pass
done
status=0
BUSTER_COMPILER=/missing/compiler run "$work/infra" full --jobs 1 > /dev/null 2>&1 || status=$?
test "$status" != 0 && grep -Fq $'result\tinfrastructure-failure' "$work/infra/result.tsv" || fail 'missing executable not infrastructure'
pass
status=0
FIXTURE_RESULT=passed BUSTER_COMPILER="$work/compiler" run "$work/profile" smoke > /dev/null 2>&1 || status=$?
test "$status" = 2 || fail 'a profile other than full was accepted'
pass
printf 'feedback fixture: %u checks passed\n' "$checks"
