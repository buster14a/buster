#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Consume the original portfolio recipes at their reviewed pilot pin.
set -euo pipefail
export LC_ALL=C TZ=UTC
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd -P)
cd "$root"
pin=83cdd8b8c57a6988ca360dd1608cdfa196319325
record=docs/measurements/compiler-portfolio-2038
probe=docs/measurements/whole-build-672-2026-11-12/scripts/tools/procbench.c
corpus_id=391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd
catalogue_sha256=5adb3942857b5e041dbe71c9033e3574d209465e8e5708d2a758f8b8e43840ce
source_id=a847fd0e625358fe201e364f709a91a5545fdc18
usage='compiler-portfolio-run.sh prepare CORPUS NEW_PREPARED | capture PREPARED CASE CPUS BASE_TREE HEAD_TREE NEW_OUTPUT | report OUTPUT READER'

stream_hash() { sha256sum | cut -d' ' -f1; }
file_hash() { stream_hash < "$1"; }
die() { printf 'compiler portfolio: %s\n' "$*" >&2; exit 1; }
check_catalogue() { test "$(file_hash "$1")" = "$catalogue_sha256"; }

download()
{
    local files=$1 path
    shift
    for path in "$@"; do
        mkdir -p "$files/${path%/*}"
        curl -fsSL --retry 2 --retry-all-errors --max-time 12 \
            "https://raw.githubusercontent.com/buster14a/buster-performance/$pin/$path" --output "$files/$path"
    done
}

prepare_inputs()
{
    local corpus=$1 destination=$2 files=$2/evidence
    mkdir "$destination"
    download "$files" "$record"/v1/{portfolio.sh,cases.tsv,generate.c,generated.sha256,musl-sources.txt,sqlite-query.c,status42.c} "$probe"
    # These are the reviewed pilot's input digests. Check executable sources
    # before sourcing or compiling any of them.
    (
        cd "$files"
        sha256sum --strict --check --status <<SUMS
$catalogue_sha256  $record/v1/cases.tsv
c4218856788217ed52d2862e2b60a50badfade9c8c16f6047b8b66b6d6fd7613  $record/v1/generate.c
b736f10a112f867ced0a8c88738b74b129ada4f6a0263cb769a1a855e08dab62  $record/v1/generated.sha256
b0012424cfd2451e536ea1ff570f61dbf344a9e5718c516cbe823d77f1e64d6d  $record/v1/musl-sources.txt
042d3a4414dd1194d898cba6daf51608bfa0a76f130436d97e269824c7861c6f  $record/v1/portfolio.sh
f3023098194b5622c7232421738e1e362ef3e30c6c9e0fd62d02a6c8dfb6cdca  $record/v1/sqlite-query.c
013689b2e5f71a8ec96df9d97f3b08f5ff6415c0a7a40e151c5e7d26e02d2a2b  $record/v1/status42.c
0b1b8bdb66bddf1d37aa1e1d0573a9ecc80c9f0edf31901930f99bb0b49267a9  $probe
SUMS
    )
    # The archived probe and recipe themselves verify the generated and third-party source identities.
    test "$(git -C "$root" rev-parse --verify "$source_id^{commit}")" = "$source_id"
    bash "$files/$record/v1/portfolio.sh" prepare "$root" "$corpus" "$destination/work"
    cc -std=c17 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror tools/performance/paired.c -lm -o "$destination/paired"
    cc -std=c17 -O2 -Wall -Wextra -Werror tools/ci/build-budget.c -o "$destination/supervisor"
    printf '%s\n' "$pin" > "$destination/pin"
    (cd "$destination" && find evidence work/fixture -type f -print0 | sort -z |
        xargs -0 sha256sum && sha256sum pin paired supervisor work/procbench work/prepared.sha256) > "$destination/preparation.sha256"
}

plan_for()
{
    local case_name=$1 count=$2
    jq --arg id "$case_name-$count" '.case=$id' tools/performance/plans/compiler-portfolio-v1.json
}

sample()
{
    local round=$1 label=$2 side=$3 reference=$4 work=$out/sample receipt=$result/procbench.tsv product
    rm -f -- "$work/stdout" "$work/stderr"
    for product in "${outputs[@]}"; do rm -f -- "$work/$product"; done
    if [[ "$state" == cold-runtime-cache ]]; then rm -rf -- "$XDG_CACHE_HOME"; fi
    compiler=${binaries[side]}
    arguments "$selection" "$lanes"
    local IFS=' '
    printf '%s|dir=%s,cpus=%s,capture,runs=1|%s\n' "$label" "$work" "${selection//,/+}" "${args[*]}" >> "$result/commands.list"
    tail -1 "$result/commands.list" > "$result/current.list"
    taskset -c "$first" "$prepared/procbench" --first "$round" --no-header --out "$out/raw" "$result/current.list" > "$receipt"
    # Validate that this invocation actually wrote each expected product.
    # A previous compiler's output must never satisfy this check.
    cp "$out/raw/$round-$label-0.0.out" "$work/stdout"
    local digest
    digest=$(cd "$work" && sha256sum stdout "${outputs[@]}" | stream_hash)
    [[ "$digest" == "$reference" ]] || die "output changed in $case_id round $round ($label)"
    awk -F '\t' -v hash="$digest" 'NF != 20 || $6 != 0 {exit 1} {print $0 "\t" hash} END {if (NR != 1) exit 1}' \
        "$receipt" >> "$result/observations.tsv"
    rm -f -- "$out/raw/$round-$label-0.0.out" "$out/raw/$round-$label-0.0.err"
}

capture()
(
    local bundle=$1 case_name=$2 selection=$3 base_tree=$4 head_tree=$5 result=$6
    : "${BUSTER_PORTFOLIO_HOST:?host fingerprint required}"
    [[ "$BUSTER_PORTFOLIO_HOST" =~ ^[0-9a-f]{64}$ ]] || die 'host fingerprint is not a digest'
    [[ "$case_name" =~ ^[a-z0-9-]+$ ]] || die 'invalid case identity'
    bundle=$(realpath -- "$bundle")
    result=$(realpath -m -- "$result")
    base_tree=$(realpath -- "$base_tree")
    head_tree=$(realpath -- "$head_tree")
    test "$(cat "$bundle/pin")" = "$pin"
    (cd "$bundle" && sha256sum --strict --check --status preparation.sha256)
    # list sources the existing v1 functions without running a benchmark.
    # The exact GitHub commit is part of every comparison recipe.
    local limit_start
    limit_start=$(date +%s%N)
    local -a binaries=("$base_tree/build/compiler" "$head_tree/build/compiler" "$base_tree/build/compiler")
    local base head base_config head_config
    base=$(git -C "$base_tree" rev-parse HEAD)
    head=$(git -C "$head_tree" rev-parse HEAD)
    base_config=$(bash tools/ci/build-benchmarks.sh --source-root "$head_tree" config-id "$base")
    head_config=$(bash tools/ci/build-benchmarks.sh --source-root "$head_tree" config-id "$head")
    [[ "$base_config" == "$head_config" ]] || die 'incompatible compiler builds'

    # Keep one path for all roles and lane counts. The debug oracle embeds its
    # compilation directory, so computing separate reference paths is unsafe.
    mkdir "$result"
    local out
    out=$(mktemp -d /dev/shm/buster-portfolio.XXXXXXXX)
    trap 'rm -rf -- "$out"' EXIT
    local here case_id state mode supported unit units oracle profile prepared compiler corpus clang allowed first lanes
    local -a flags sources libs outputs driver args
    local pinned
    # shellcheck source=/dev/null
    source "$bundle/evidence/$record/v1/portfolio.sh" list > "$result/catalogue.tsv"
    check_catalogue "$result/catalogue.tsv"
    local row
    row=$(awk -F '\t' -v id="$case_name" '$1 == id' "$result/catalogue.tsv")
    [[ -n "$row" && "$row" != *$'\n'* ]] || die "unknown portfolio case $case_name"
    IFS=$'\t' read -r case_id profile state mode supported unit units oracle <<< "$row"
    prepared=$(safe_path "$bundle/work")
    clang=$(command -v "${CLANG:-clang}")
    corpus=$prepared/corpus
    select_cpus "$selection"
    recipe
    local side cpu governor
    local -a expected=() binary_sha=()
    for side in 0 1; do
        compiler=$(safe_path "${binaries[side]}")
        test -x "$compiler"
        binary_sha+=("$(file_hash "$compiler")")
        qualify "$out/reference-$side" "$first" 1
        if ((lanes > 1)); then
            qualify "$out/selected-$side" "$selection" "$lanes"
            cmp "$out/reference-$side/output.sha256" "$out/selected-$side/output.sha256"
            cp "$out/selected-$side/output.sha256" "$result/selected-$side.sha256"
        fi
        cp "$out/reference-$side/output.sha256" "$result/reference-$side.sha256"
        expected+=("$(file_hash "$result/reference-$side.sha256")")
        rm -rf -- "$out/reference-$side" "$out/selected-$side"
    done
    expected+=("${expected[0]}")
    plan_for "$case_id" "$lanes" > "$result/plan.json"
    "$bundle/paired" order "$result/plan.json" > "$result/order.tsv"
    mkdir "$out/sample" "$out/raw"
    export XDG_CACHE_HOME="$out/sample/cache"
    lscpu -p=CPU,CORE,SOCKET,ONLINE > "$result/topology.csv"
    {
        printf 'cpus\t%s\nallowed\t%s\n' "$selection" "$allowed"
        printf 'smt_active\t%s\n' "$(cat /sys/devices/system/cpu/smt/active)"
        cat /sys/kernel/mm/transparent_hugepage/enabled
        for cpu in ${selection//,/ }; do
            governor=/sys/devices/system/cpu/cpu$cpu/cpufreq/scaling_governor
            if [[ -r "$governor" ]]; then printf '%s\t%s\n' "$cpu" "$(cat "$governor")"; fi
        done
    } > "$result/placement.tsv"
    printf '%s\n' "$(( $(date +%s%N) - limit_start ))" > "$result/qualification-ns"
    ps -eo psr,pcpu,pid,etimes,user,comm --sort=-pcpu > "$result/busy-before"
    cat /proc/loadavg > "$result/load-before"
    printf 'round\tline\tlabel\trun\twarmup\tstatus\twall_ns\tspan_ns\tsettle_ns\tuser_us\tsys_us\tminflt\tmajflt\tnvcsw\tnivcsw\tmaxrss_kb\tlate_user_us\tlate_sys_us\tlate_minflt\tlate_count\toutput_sha256\n' > "$result/observations.tsv"
    local round label
    while IFS=$'\t' read -r round label side; do
        sample "$round" "$label" "$side" "${expected[side]}"
    done < "$result/order.tsv"
    for side in 0 1; do
        [[ "${binary_sha[side]}" == "$(file_hash "${binaries[side]}")" ]] || die 'compiler identity changed during capture'
    done
    rm "$result/current.list" "$result/procbench.tsv"
    cat /proc/loadavg > "$result/load-after"
    ps -eo psr,pcpu,pid,etimes,user,comm --sort=-pcpu > "$result/busy-after"
    local wall_ns=$(( $(date +%s%N) - limit_start ))
    local harness toolchain topology recipe_id probe_binary
    probe_binary=$(file_hash "$prepared/procbench")
    harness=$( { printf '%s\n' "$pin" "$probe_binary"; sha256sum tools/ci/compiler-portfolio-run.sh src/buster/compiler/profile_order.h; } | stream_hash)
    toolchain=$( { sha256sum < "$clang"; sha256sum < "$(command -v ld)"; } | stream_hash)
    topology=$( { printf '%s\n' "$BUSTER_PORTFOLIO_HOST"; cat "$result/topology.csv" "$result/placement.tsv"; } | stream_hash)
    recipe_id=$( { printf '%s\n' "$base_config" "${BUSTER_EXIT_HELPER:-default}" "${BUSTER_HUGE_PAGES:-default}"; file_hash "$result/plan.json"; } | stream_hash)
    jq -n --arg id "compiler-portfolio-v1-$case_id-$lanes" --arg revision "$(git rev-parse HEAD)" --arg recorded "$(date -u +%FT%TZ)" \
        --arg case "$case_id" --arg state "$state" --arg unit "$unit" --arg cpus "$selection" --argjson units "$units" --argjson cores "$lanes" \
        --arg base "$base" --arg head "$head" --arg a "${binary_sha[0]}" --arg b "${binary_sha[1]}" \
        --arg oa "${expected[0]}" --arg ob "${expected[1]}" --arg config "$base_config" \
        --arg host "$topology" --arg host_receipt "$BUSTER_PORTFOLIO_HOST" --arg toolchain "$toolchain" --arg pin "$pin" --arg corpus "$corpus_id" \
        --arg harness "$harness" --arg probe "$probe_binary" --arg recipe "$recipe_id" --arg plan "$(file_hash "$result/plan.json")" --argjson wall_ns "$wall_ns" \
        --arg sha "$(file_hash "$result/observations.tsv")" --arg bytes "$(stat -c %s "$result/observations.tsv")" '
        {format:"buster-benchmark",version:1,id:$id,kind:"measured",status:"complete",recorded_at:$recorded,
         producer:{name:"compiler-portfolio",version:"1",revision:$revision},
         resources:[{id:"observations",format:"procbench-paired-v1",path:"observations.tsv",sha256:$sha,bytes:$bytes}],
         limitations:["Same executable pair across sequential Williams blocks", "Driver RSS is an individual-process peak", "PMU and aggregate memory require separate diagnostic captures"],
         extensions:{portfolio:{version:1,pin:$pin,case:$case,state:$state,work_unit:$unit,work_units:$units,cores:$cores,cpus:$cpus,
                     acquisition_ns:$wall_ns,host_receipt:$host_receipt,probe_sha256:$probe},
             paired:{plan_sha256:$plan,toolchain:$toolchain,corpus:$corpus,host:$host,harness:$harness,recipe:$recipe,
               build_config:{main:$config,head:$config},
               main:{source:$base,binaries:[$a],output_sha256:$oa},head:{source:$head,binaries:[$b],output_sha256:$ob},
               "main-again":{source:$base,binaries:[$a],output_sha256:$oa}}}}' > "$result/manifest.bmf.json"
    report "$result" "$bundle/paired" > "$result/verdict.json"
    printf 'BUSTER_COMPILER_PORTFOLIO_RESOURCE %s %s\n' "$case_id-$lanes" "$(file_hash "$result/manifest.bmf.json")"
)

report()
{
    local result=$1 reader=$2 manifest=$1/manifest.bmf.json case_name cores side role
    case_name=$(jq -er '.extensions.portfolio.case | select(test("^[a-z0-9-]+$"))' "$manifest")
    cores=$(jq -er '.extensions.portfolio.cores | select(. == 1 or . == 2 or . == 4 or . == 8)' "$manifest")
    cmp "$result/plan.json" <(plan_for "$case_name" "$cores")
    jq -e --arg pin "$pin" --arg corpus "$corpus_id" '
        .extensions.portfolio.pin == $pin and .extensions.paired.corpus == $corpus and
        (.extensions.portfolio.work_units | type == "number" and . > 0) and
        (.extensions.portfolio.acquisition_ns | type == "number" and . > 0)' "$manifest" > /dev/null
    for side in 0 1; do
        role=main
        if ((side == 1)); then role=head; fi
        test "$(file_hash "$result/reference-$side.sha256")" = "$(jq -er --arg role "$role" '.extensions.paired[$role].output_sha256' "$manifest")"
        if ((cores > 1)); then cmp "$result/reference-$side.sha256" "$result/selected-$side.sha256"; fi
    done
    "$reader" report "$result/plan.json" "$manifest" | jq --slurpfile manifest "$manifest" '
        .portfolio=$manifest[0].extensions.portfolio | .portfolio.work_units_per_second=
          ([.metrics[] | select(.name == "settled_ms") | .units[] | map(if . > 0 then ($manifest[0].extensions.portfolio.work_units * 1000 / .) else null end)])'
}

case "${1-}" in
    catalogue)
        [[ $# == 2 ]]
        path=$2/evidence/$record/v1/cases.tsv
        check_catalogue "$path"
        cat "$path"
        ;;
    check-catalogue)
        [[ $# == 2 ]]
        check_catalogue "$2"
        ;;
    prepare)
        [[ $# == 3 ]] || die "$usage"
        prepare_inputs "$2" "$3"
        ;;
    capture)
        [[ $# == 7 ]] || die "$usage"
        bundle=$(realpath -- "$2")
        # Prefer the enclosing campaign's tighter deadline. This limit also
        # makes one-case manual captures safe under the shared lock.
        limit=${BUSTER_PORTFOLIO_TIMEOUT:-150}
        [[ "$limit" =~ ^[1-9][0-9]{0,2}$ && "$limit" -le 150 ]]
        exec timeout --kill-after=10s "${limit}s" "$bundle/supervisor" build bash "$0" _capture "${@:2}"
        ;;
    _capture)
        [[ $# == 7 ]] || die "$usage"
        capture "${@:2}"
        ;;
    report)
        [[ $# == 3 ]] || die "$usage"
        report "$2" "$3"
        ;;
    *) die "$usage" ;;
esac
