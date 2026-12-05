#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
set -euo pipefail
export LC_ALL=C
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd -P)
cli="$root/tools/ci/compiler-portfolio-run.sh"
usage='compiler-portfolio-profile.sh run PROFILE CORES BASE_TREE HEAD_TREE CORPUS SCRATCH NEW_OUTPUT | replay PROFILE CORES BASE_SHA HEAD_SHA OUTPUT READER | summary REPORT_JSONL'
operation=${1:?$usage}

if [[ "$operation" == summary ]]; then
    [[ $# == 2 ]] || exit 2
    exec jq -r '
        def rounded: (. * 1000 | round) / 1000;
        def median: sort | length as $n | (.[(($n-1)/2 | floor)] + .[($n/2 | floor)]) / 2;
        if .portfolio then
            . as $case | ([.metrics[]? | select(.name == "settled_ms")][0]) as $latency |
            if ($latency.candidate.interval_log | length) == 2 then
                ($latency.units | map(.[0]) | median | rounded) as $base |
                ($latency.units | map(.[1]) | median | rounded) as $head |
                ($latency.candidate.interval_log | map((exp - 1) * 100 | rounded)) as $interval |
                "- \($case.portfolio.case), \($case.portfolio.cores) cores: **\($case.verdict)**. Base \($base) ms, candidate \($head) ms, effect \($latency.candidate.effect_pct | rounded)% [\($interval[0])%, \($interval[1])%] across \($case.independent_units) blocks."
            else
                "- \($case.portfolio.case), \($case.portfolio.cores) cores: **\($case.verdict)**."
            end
        else
            "- \(.cores) cores: \(.profile_ns/1e9 | rounded) seconds for preparation, capture and verification."
        end' "$2"
fi

profile=${2:?$usage}
cores=${3:?$usage}
case "$profile" in nightly|targeted) ;; *) exit 2 ;; esac
case "$cores" in
    1) cpus=2 ;;
    2) cpus=2,0 ;;
    4) cpus=2,0,1,3 ;;
    8) cpus=2,0,1,3,4,5,6,7 ;;
    *) exit 2 ;;
esac

select_cases()
{
    awk -F '\t' -v profile="$profile" -v core="$cores" '
        $2 == profile && index("," $5 ",", "," core ",") {print $1}
    ' "$1"
}

case "$operation" in
    run)
        [[ $# == 8 ]] || exit 2
        export BUSTER_PORTFOLIO_TIMEOUT=60
        base_tree=$4 head_tree=$5 corpus=$6 scratch=$7 output=$8
        mkdir "$output"
        started=$(date +%s%N)
        bundle=$scratch/prepared
        bash "$cli" prepare "$corpus" "$bundle"
        bash "$cli" catalogue "$bundle" > "$output/catalogue.tsv"
        select_cases "$output/catalogue.tsv" > "$output/expected.txt"
        test -s "$output/expected.txt"
        failed=0
        while IFS= read -r name; do
            status=0
            bash "$cli" capture "$bundle" "$name" "$cpus" "$base_tree" "$head_tree" "$output/$name" || status=$?
            printf '%s\t%s\n' "$name" "$status" >> "$output/case-status.tsv"
            if ((status != 0)); then failed=1; fi
        done < "$output/expected.txt"
        bash "$root/tools/ci/fetch-corpus.sh" --verify "$corpus"
        printf '%s\n' "$(( $(date +%s%N) - started ))" > "$output/profile-ns"
        exit "$failed"
        ;;
    replay)
        [[ $# == 7 ]] || exit 2
        base=$4 head=$5 output=$6 reader=$7
        [[ "$base" =~ ^[0-9a-f]{40}$ && "$head" =~ ^[0-9a-f]{40}$ ]]
        cmp "$output/expected.txt" <(select_cases "$output/catalogue.tsv")
        bash "$cli" check-catalogue "$output/catalogue.tsv"
        test -s "$output/expected.txt"
        bounded_ns=$(cat "$output/profile-ns")
        [[ "$bounded_ns" =~ ^[1-9][0-9]{0,11}$ ]]
        cmp "$output/expected.txt" <(cut -f1 "$output/case-status.tsv")
        awk -F '\t' 'NF != 2 || $2 !~ /^(0|[1-9][0-9]*)$/ || $2 > 255 {exit 1}' "$output/case-status.tsv"
        while IFS= read -r name; do
            row=$(awk -F '\t' -v name="$name" '$1 == name {print $3, $6, $7}' "$output/catalogue.tsv")
            read -r state work_unit work_units <<< "$row"
            if grep -Fqx "$name"$'\t0' "$output/case-status.tsv" && report=$(bash "$cli" report "$output/$name" "$reader") &&
                checked=$(printf '%s\n' "$report" | jq -ce --arg base "$base" --arg head "$head" --arg name "$name" --arg cpus "$cpus" \
                    --arg state "$state" --arg unit "$work_unit" --argjson count "$work_units" --argjson cores "$cores" \
                    'select(.kind == "measured" and .identity.main.source == $base and .identity.head.source == $head and
                        .portfolio.case == $name and .portfolio.cpus == $cpus and .portfolio.state == $state and .portfolio.cores == $cores and
                        .portfolio.work_unit == $unit and .portfolio.work_units == $count)'); then
                printf '%s\n' "$checked"
            else
                jq -cn --arg name "$name" --argjson cores "$cores" \
                    '{portfolio:{case:$name,cores:$cores},verdict:"invalid_incomplete",independent_units:0}'
            fi
        done < "$output/expected.txt"
        jq -cn --arg profile "$profile" --argjson cores "$cores" --argjson ns "$bounded_ns" '{profile:$profile,cores:$cores,profile_ns:$ns}'
        ;;
    *) exit 2 ;;
esac
