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
printf 'measure=,import,\nbaselines=false\n' > "$work/selection"
"$work/bench-run" plan --mode named --selection "$work/selection" --workflow "$root/.github/workflows/9700x.yml" \
    --directory "$work/import" > "$work/import.json"
jq -e '.include == [{group:"block-0"}]' "$work/import.json" > /dev/null
test "$(cat "$work/import/blocks.tsv")" = $'block-0\timport'
grep -F './build/compiler benchmark-import' "$work/import/"step-*.sh > /dev/null
! grep -R -F 'benchmark-link' "$work/import" > /dev/null
cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing "$root/tools/ci/bench.c" -lm -o "$work/bench"
"$work/bench" select --mode named --selector baselines --output "$work/baselines-selection"
"$work/bench-run" plan --mode named --selection "$work/baselines-selection" --workflow "$root/.github/workflows/9700x.yml" \
    --directory "$work/baselines" > "$work/baselines.json"
test "$(cat "$work/baselines/blocks.tsv")" = $'block-0\tbaselines'
grep -F 'Benchmark-the-floors' "$work/baselines/plan.tsv" > /dev/null
"$work/bench-run" plan --mode full --selection "$work/selection" --workflow "$root/.github/workflows/9700x.yml" \
    --directory "$work/full" > "$work/full.json"
jq -e '.include | length == 8' "$work/full.json" > /dev/null
test "$(cut -f2 "$work/full/blocks.tsv" | sort -u | wc -l)" = "$(wc -l < "$work/full/blocks.tsv")"
test "$(cut -f2 "$work/full/plan.tsv" | sort -u | wc -l)" = "$(wc -l < "$work/full/plan.tsv")"
test "$(wc -l < "$work/full/blocks.tsv")" -ge 12
grep -F 'Benchmark-the-whole-link-against-GNU-ld-lld-mold-and-wild' "$work/full/plan.tsv" > /dev/null
grep -F 'Benchmark-foreign-string-pooling-through-executable-output' "$work/full/plan.tsv" > /dev/null
grep -F 'Benchmark-the-floors' "$work/full/plan.tsv" > /dev/null
for script in "$work/full/"*.sh; do bash -n "$script"; done
! grep -R -F '${{' "$work/full" > /dev/null

# The warmup and the sample share a checkout, but each gets its own scratch directory.
mkdir -p "$work/lanes/build" "$work/lanes-warmup" "$work/lanes-sample"
cat > "$work/lanes/build/compiler" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
case "$1" in
    benchmark-lanes)
        set -o noclobber
        printf 'fixture\n' > "$RUNNER_TEMP/lanes-scratch" ;;
    *) exit 2 ;;
esac
SH
chmod +x "$work/lanes/build/compiler"
(
    cd "$work/lanes"
    for invocation in warmup sample; do
        RUNNER_TEMP="$work/lanes-$invocation" BENCH_PLAN_DIR="$work/full" bash "$work/full/lanes.sh"
    done
)
grep -qx fixture "$work/lanes-warmup/lanes-scratch"
grep -qx fixture "$work/lanes-sample/lanes-scratch"
before=$(sha256sum "$work/full/plan.tsv")
if "$work/bench-run" plan --mode full --selection "$work/selection" --workflow "$root/.github/workflows/9700x.yml" \
    --directory "$work/full" > /dev/null 2>&1; then echo 'overwrote a prepared plan' >&2; exit 1; fi
test "$before" = "$(sha256sum "$work/full/plan.tsv")"
if "$work/bench-run" report --mode compare --timing "$work/missing" > "$work/incomplete.json"; then
    echo 'missing timing evidence passed' >&2; exit 1
fi
jq -e '.status == "invalid_incomplete" and (has("values") | not)' "$work/incomplete.json" > /dev/null

repo="$work/controller"
mkdir -p "$repo/tools/ci" "$repo/.github/workflows" "$repo/src/buster/compiler" "$work/runner"
cp "$root/tools/ci/bench-run.c" "$root/tools/ci/bench-run.sh" "$root/tools/ci/changes.c" "$repo/tools/ci/"
cp "$root/.github/workflows/9700x.yml" "$repo/.github/workflows/"
cp "$root/src/buster/compiler/profile.c" "$root/src/buster/compiler/profile_order.h" "$repo/src/buster/compiler/"
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
git -C "$repo" -c init.templateDir= init -q
git -C "$repo" add .
git -C "$repo" -c core.hooksPath=/dev/null -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm fixture
sha=$(git -C "$repo" rev-parse HEAD)
tree=$(git -C "$repo" rev-parse 'HEAD^{tree}')
recipe=$(git -C "$repo" ls-tree -rz "$sha" -- .github/workflows/9700x.yml tools/ci tools/performance \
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
selection	$selection
mode	named
EOF
export RUNNER_TEMP="$work/runner"
bash "$repo/tools/ci/bench-run.sh" --validate "$work/request" "$work/selection" block-0 "$work/validated"
test "$(cat "$work/validated/groups.txt")" = import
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
printf 'measure=,lanes,\nbaselines=false\n' > "$work/tampered-selection"
reject "$work/request" "$work/tampered-selection"
reject "$work/request" "$work/selection" block-8
printf '\n# changed without a controller revision\n' >> "$repo/tools/ci/bench-run.sh"
reject "$work/request" "$work/selection"
echo 'requested benchmark extraction and worker receipt fixtures: passed'
