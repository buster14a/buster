#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# No network, compiler execution, native runner or host lock. Tests trusted recipe extraction and evidence readers,
# and validates the worker's immutable receipt handling in an isolated tiny Git repository.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing "$root/tools/ci/bench-run.c" -lm -o "$work/bench-run"
"$work/bench-run" --self-test --root "$root"
cc -std=c17 -O2 -Wall -Wextra -Werror "$root/tools/ci/bench-run-observe.c" -lm -o "$work/bench-run-observe"
"$work/bench-run-observe" --self-test
printf 'measure=,lexer,\nchecker=false\n' > "$work/selection"
"$work/bench-run" plan --mode named --selection "$work/selection" --workflow "$root/.github/workflows/9700x.yml" \
    --directory "$work/lexer" > "$work/lexer.json"
jq -e '.include == [{group:"block-0"}]' "$work/lexer.json" > /dev/null
test "$(cat "$work/lexer/blocks.tsv")" = $'block-0\tlexer'
grep -F 'benchmark-lexer src' "$work/lexer/step-000.sh" > /dev/null
! grep -R -F 'benchmark-checker' "$work/lexer" > /dev/null
cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing "$root/tools/ci/bench.c" -lm -o "$work/bench"
"$work/bench" select --mode named --selector compile_time --output "$work/portfolio-selection"
"$work/bench-run" plan --mode named --selection "$work/portfolio-selection" --workflow "$root/.github/workflows/9700x.yml" \
    --directory "$work/portfolio" > "$work/portfolio.json"
test "$(cat "$work/portfolio/blocks.tsv")" = $'block-0\tcompile_time'
"$work/bench-run" plan --mode full --selection "$work/selection" --workflow "$root/.github/workflows/9700x.yml" \
    --directory "$work/full" > "$work/full.json"
jq -e '.include | length == 8' "$work/full.json" > /dev/null
test "$(cut -f2 "$work/full/blocks.tsv" | sort -u | wc -l)" = "$(wc -l < "$work/full/blocks.tsv")"
test "$(cut -f2 "$work/full/plan.tsv" | sort -u | wc -l)" = "$(wc -l < "$work/full/plan.tsv")"
test "$(wc -l < "$work/full/blocks.tsv")" -ge 40
grep -F 'Benchmark-source-position-environments-in-isolation-and-after-scalar-work' "$work/full/plan.tsv" > /dev/null
grep -F 'Time-speedtest1-and-Lua-s-scripts-by-both-tiers-clang-O0-and-O2-and-tcc' "$work/full/plan.tsv" > /dev/null
grep -F 'Hold-sqlite3-c-s-compile-to-its-instructions-baseline' "$work/full/plan.tsv" > /dev/null
for script in "$work/full/"*.sh; do bash -n "$script"; done
! grep -R -F '${{' "$work/full" > /dev/null
! grep -R -F /var/lib/buster-9700x/corpora "$work/full" > /dev/null
test ! -e "$work/full/program-quality-block.txt"

# The warmup and the sample share a checkout, but each gets its own scratch directory.
mkdir -p "$work/dominators/build" "$work/dominators-warmup" "$work/dominators-sample"
cat > "$work/dominators/build/compiler" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
case "$1" in
    test-ir-source)
        test "$2" = --dominators-cfg
        set -o noclobber
        printf 'fixture\n' > "$3" ;;
    benchmark-dominators)
        if [ "$#" -gt 1 ]; then test "$2" = --cfg && grep -qx fixture "$3"; fi ;;
    *) exit 2 ;;
esac
SH
chmod +x "$work/dominators/build/compiler"
(
    cd "$work/dominators"
    for invocation in warmup sample; do
        RUNNER_TEMP="$work/dominators-$invocation" BENCH_PLAN_DIR="$work/full" bash "$work/full/dominators.sh"
    done
)

printf 'measure=,\nchecker=false\ntier1_programs=true\nhelpers=true\n' > "$work/program-selection"
"$work/bench-run" plan --mode compare --selection "$work/program-selection" --workflow "$root/.github/workflows/9700x.yml" \
    --directory "$work/program" > /dev/null
quality_block=$(cat "$work/program/program-quality-block.txt")
grep -Fx "$quality_block"$'\ttier1_programs' "$work/program/blocks.tsv" > /dev/null
! grep -R -F 'program-quality.sh capture' "$work/program" > /dev/null
before=$(sha256sum "$work/full/plan.tsv")
if "$work/bench-run" plan --mode full --selection "$work/selection" --workflow "$root/.github/workflows/9700x.yml" \
    --directory "$work/full" > /dev/null 2>&1; then echo 'overwrote a prepared plan' >&2; exit 1; fi
test "$before" = "$(sha256sum "$work/full/plan.tsv")"
if "$work/bench-run" report --mode compare --timing "$work/missing" > "$work/incomplete.json"; then
    echo 'missing timing evidence passed' >&2; exit 1
fi
jq -e '.status == "invalid_incomplete" and (has("values") | not)' "$work/incomplete.json" > /dev/null

repo="$work/controller"
mkdir -p "$repo/tools/ci" "$repo/.github/workflows" "$repo/src/buster/compiler" "$repo/tools/performance/plans" "$work/runner"
cp "$root/tools/ci/bench-run.c" "$root/tools/ci/bench-run.sh" "$root/tools/ci/changes.c" "$repo/tools/ci/"
cp "$root/.github/workflows/9700x.yml" "$repo/.github/workflows/"
cp "$root/src/buster/compiler/profile.c" "$root/src/buster/compiler/profile_order.h" "$repo/src/buster/compiler/"
cp "$root/tools/performance/plans/checker-sqlite.json" "$repo/tools/performance/plans/"
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
git -C "$repo" -c init.templateDir= init -q
git -C "$repo" add .
git -C "$repo" -c core.hooksPath=/dev/null -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm fixture
sha=$(git -C "$repo" rev-parse HEAD)
tree=$(git -C "$repo" rev-parse 'HEAD^{tree}')
recipe=$(git -C "$repo" ls-tree -rz "$sha" -- .github/workflows/9700x.yml tools/ci tools/performance tools/allcore/allcore.c \
    src/buster/compiler/profile.c src/buster/compiler/profile_order.h | sha256sum | cut -d' ' -f1)
selection=$(sha256sum < "$work/selection" | cut -d' ' -f1)
cat > "$work/request" <<EOF
pr	1432
head	$sha
head_tree	$tree
base	$sha
base_tree	$tree
controller	$sha
key	$(printf '%064d' 1)
recipe	$recipe
corpus	391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd
selection	$selection
mode	named
EOF
export RUNNER_TEMP="$work/runner"
bash "$repo/tools/ci/bench-run.sh" --validate "$work/request" "$work/selection" block-0 "$work/validated"
test "$(cat "$work/validated/groups.txt")" = lexer
reject()
{
    if bash "$repo/tools/ci/bench-run.sh" --validate "$1" "$2" "${3:-block-0}" "$work/rejected" > /dev/null 2>&1; then
        echo 'invalid native receipt accepted' >&2; exit 1
    fi
}
cp "$work/request" "$work/duplicate"
printf 'head\t%s\n' "$sha" >> "$work/duplicate"
reject "$work/duplicate" "$work/selection"
sed "s/^controller.*/controller\t$(printf '%040d' 1)/" "$work/request" > "$work/moved-controller"
reject "$work/moved-controller" "$work/selection"
sed 's/^mode.*/mode\tunknown/' "$work/request" > "$work/unknown-mode"
reject "$work/unknown-mode" "$work/selection"
printf 'measure=,types,\nchecker=false\n' > "$work/tampered-selection"
reject "$work/request" "$work/tampered-selection"
reject "$work/request" "$work/selection" block-8
printf '\n# changed without a controller revision\n' >> "$repo/tools/ci/bench-run.sh"
reject "$work/request" "$work/selection"
echo 'requested benchmark extraction and worker receipt fixtures: passed'
