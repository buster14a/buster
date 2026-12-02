#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Hosted qualification of the pinned corpus definition and its archived native pilot.
set -euo pipefail
export LC_ALL=C

pin=${1:?usage: compiler-portfolio.sh PERFORMANCE_COMMIT [PERFORMANCE_CHECKOUT]}
[[ "$pin" =~ ^[0-9a-f]{40}$ && $# -le 2 ]]
checkout=${2-}
if [[ -n "$checkout" ]]; then
    test "$(git -C "$checkout" rev-parse HEAD)" = "$pin"
fi

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
portfolio=docs/measurements/compiler-portfolio-2038
pilot=$portfolio/benchpress-pilot-2026-11-30
probe=docs/measurements/whole-build-672-2026-11-12/scripts/tools/procbench.c

fetch()
{
    local path=$1
    mkdir -p -- "$work/${path%/*}"
    if [[ -n "$checkout" ]]; then
        git -C "$checkout" show "$pin:$path" > "$work/$path"
    else
        curl --fail --silent --show-error --location --retry 2 --max-time 20 \
            "https://raw.githubusercontent.com/buster14a/buster-performance/$pin/$path" --output "$work/$path"
    fi
}

for name in README.md cases.tsv cost-reference.tsv generate.c generated.sha256 musl-sources.txt portfolio.sh sqlite-query.c status42.c; do
    fetch "$portfolio/v1/$name"
done
for name in blocks.tsv build.txt collect.sh host-receipts.txt memory.tsv observations.tsv output-checks.tsv pilot.sh summaries.tsv; do
    fetch "$pilot/raw/$name"
done
fetch "$pilot/SHA256SUMS"
fetch "$probe"

cd -- "$work"
(cd -- "$pilot" && sha256sum --strict --check SHA256SUMS)
# Bind the checked-in definition and existing probe to the bytes from the pilot.
sed -n '/^## Source and harness hashes$/,$ { /^[0-9a-f]\{64\}  docs\/measurements\//p; }' \
    "$pilot/raw/build.txt" > harness.sha256
test "$(wc -l < harness.sha256)" -eq 10
sha256sum --strict --check harness.sha256

v1=$portfolio/v1
cc -std=c17 -O2 -Wall -Wextra -Werror "$v1/generate.c" -o "$work/generate"
cc -std=c17 -O2 "$probe" -o "$work/procbench"
mkdir fixture
(cd fixture && "$work/generate" && sha256sum --strict --check --status "../$v1/generated.sha256")

for script in "$v1/portfolio.sh" "$pilot/raw/pilot.sh" "$pilot/raw/collect.sh"; do
    bash -n "$script"
done
bash "$v1/portfolio.sh" list nightly > nightly.tsv
bash "$v1/portfolio.sh" list targeted > targeted.tsv
{
    awk -F '\t' 'BEGIN { OFS="\t" } FNR > 1 {
        count = split($5, cores, ",")
        for (i = 1; i <= count; i++) print $2, $1, cores[i]
    }' nightly.tsv targeted.tsv
    for profile in pmu memory; do
        for cores in 1 2 4 8; do
            printf '%s\tmany-units\t%d\n' "$profile" "$cores"
        done
    done
} | sort > expected.tsv
awk -F '\t' 'BEGIN { OFS="\t" } NR > 1 {
    if ($5 != "0" || $6 <= 0 || $6 > $7 || $7 > $8 || $8 > $9) exit 1
    print $1, $2, $3
}' "$pilot/raw/blocks.tsv" | sort > actual.tsv
cmp expected.tsv actual.tsv
awk -F '\t' 'BEGIN { OFS="\t" } NR > 1 {
    block = $1 FS $2 FS $3
    output = block FS $6
    if (length($5) != 64 || $5 ~ /[^0-9a-f]/ || (output in digest && digest[output] != $5)) exit 1
    digest[output] = $5
    if ($4 == "reference") print $1, $2, $3
}' "$pilot/raw/output-checks.tsv" | sort -u > qualified.tsv
cmp actual.tsv qualified.tsv
printf 'Compiler portfolio v1: regenerated fixtures and verified %s native pilot blocks at %s\n' \
    "$(wc -l < actual.tsv)" "$pin"
