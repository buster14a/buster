#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# One requested native block, called only after the hosted and lock-time trust checks.
# The runner hook owns the existing fair host lock; never take a nested lock here.
#
# bench-run.sh REQUEST_TSV SELECTION_FILE BLOCK OUTPUT_DIR
# bench-run.sh --validate REQUEST_TSV SELECTION_FILE BLOCK OUTPUT_DIR  (offline receipt/plan validation only)
#
# All command text comes from the immutable controller checkout. Artifact fields are data, never sourced.
# The existing build-budget supervisor reaps descendants before the outer process removes any worktree.
set -euo pipefail
shopt -s inherit_errexit
control=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
script="$control/tools/ci/bench-run.sh"
inside=false
validate=false
if [ "${1:-}" = --inside ]; then inside=true; shift; fi
if [ "${1:-}" = --validate ]; then validate=true; shift; fi
[ "$#" -eq 4 ]
request=$(realpath -- "$1")
selection_file=$(realpath -- "$2")
block=$3
output=$(realpath -m -- "$4")
[[ "$block" =~ ^block-[0-7]$ ]]
[[ "$output" != *$'\n'* && "$output" != *$'\r'* ]]
mkdir -p "$output"

request_value()
{
    local field=$1
    awk -F '\t' -v field="$field" '$1 == field { if (NF != 2 || found++) exit 2; value=$2 } END { if (found != 1) exit 2; print value }' "$request"
}
hash() { sha256sum | cut -d' ' -f1; }
head=$(request_value head)
head_tree=$(request_value head_tree)
base=$(request_value base)
base_tree=$(request_value base_tree)
controller=$(request_value controller)
key=$(request_value key)
recipe=$(request_value recipe)
corpus=$(request_value corpus)
selection=$(request_value selection)
mode=$(request_value mode)
pr=$(request_value pr)
[[ "$pr" =~ ^[1-9][0-9]*$ ]]
for value in "$head" "$head_tree" "$base" "$base_tree" "$controller"; do [[ "$value" =~ ^[0-9a-f]{40}$ ]]; done
for value in "$key" "$recipe" "$corpus" "$selection"; do [[ "$value" =~ ^[0-9a-f]{64}$ ]]; done
case "$mode" in selected|named|compare|full) ;; *) exit 2 ;; esac
[ "$(hash < "$selection_file")" = "$selection" ]
[ "$(git -C "$control" rev-parse HEAD)" = "$controller" ]
[ -z "$(git -C "$control" status --porcelain --untracked-files=no)" ]
control_tree=$(git -C "$control" rev-parse 'HEAD^{tree}')
actual_recipe=$(git -C "$control" ls-tree -rz "$controller" -- .github/workflows/9700x.yml tools/ci tools/performance tools/allcore/allcore.c src/buster/compiler/profile.c src/buster/compiler/profile_order.h | hash)
[ "$actual_recipe" = "$recipe" ]
[ "$corpus" = 391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd ]

if [ "$inside" = false ]; then
    work=$(mktemp -d "${RUNNER_TEMP:-/tmp}/bench-request.XXXXXXXX")
    # Before any child can build or measure, failed plan validation has only this owned temporary tree to remove.
    trap 'rm -rf -- "$work"' EXIT
    export BENCH_WORK=$work
    cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing "$control/tools/ci/bench-run.c" -lm -o "$work/bench-run"
    "$work/bench-run" plan --mode "$mode" --selection "$selection_file" --workflow "$control/.github/workflows/9700x.yml" \
        --directory "$work/plan" > "$output/matrix.json"
    awk -F '\t' -v block="$block" '$1 == block { print $2 }' "$work/plan/blocks.tsv" > "$output/groups.txt"
    test -s "$output/groups.txt"
    cp "$work/plan/plan.tsv" "$work/plan/blocks.tsv" "$output/"
    if [ "$validate" = true ]; then
        rm -rf -- "$work"
        exit 0
    fi
    # These are credentials for control-plane work, never candidate build or measurement inputs. No secrets are
    # added to a native job. Public Git/corpus reads below use the same content-addressed helpers as 9700x.yml.
    unset GH_TOKEN GITHUB_TOKEN GH_ENTERPRISE_TOKEN GITHUB_ENTERPRISE_TOKEN ACTIONS_ID_TOKEN_REQUEST_TOKEN
    unset BASH_ENV ENV LD_PRELOAD BUSTER_C_TESTSUITE_URL BUSTER_C_TESTSUITE_COMMIT BUSTER_SQLITE_URL BUSTER_SQLITE_COMMIT BUSTER_PERFORMANCE_URL
    cc -std=c17 -O2 -Wall -Wextra -Werror "$control/tools/ci/build-budget.c" -o "$work/build-budget"
    trap - EXIT
    supervised=''
    interrupted=0
    stop()
    {
        interrupted=$1
        trap '' INT TERM HUP
        if [ -n "$supervised" ]; then kill -TERM "$supervised" 2>/dev/null || true; fi
    }
    trap 'stop 130' INT
    trap 'stop 143' TERM
    trap 'stop 129' HUP
    # Keep cleanup outside the supervisor: its exit proves no candidate/benchmark descendant is still running.
    bound=1080
    if [ "$mode" = full ]; then bound=1380; fi
    timeout --kill-after=20s "${bound}s" "$work/build-budget" build bash "$script" --inside "$request" "$selection_file" "$block" "$output" \
        > "$output/native.log" 2>&1 &
    supervised=$!
    status=0
    wait "$supervised" || status=$?
    if [ "$interrupted" -ne 0 ]; then
        wait "$supervised" || true
        status=$interrupted
    fi
    trap - INT TERM HUP
    if [ ! -f "$work/build-directory" ] && [ -f "$work/build.outputs" ]; then
        awk -F '=' '$1 == "directory" { print substr($0, 11) }' "$work/build.outputs" > "$work/build-directory"
    fi
    if [ -s "$work/build-directory" ]; then
        directory=$(cat "$work/build-directory")
        bash "$control/tools/ci/build-benchmarks.sh" --source-root "$work/head" cleanup "$directory" >> "$output/native.log" 2>&1 || status=1
    fi
    for tree in recipe head; do
        if [ -f "$work/$tree/.git" ]; then
            git -C "$control" worktree remove --force "$work/$tree" >> "$output/native.log" 2>&1 || status=1
        fi
    done
    result=invalid_incomplete
    if [ "$status" -eq 0 ] && [ -f "$output/metrics.json" ]; then result=complete; fi
    if [ ! -f "$output/metrics.json" ]; then printf '[]\n' > "$output/metrics.json"; fi
    jq -n --arg key "$key" --arg group "$block" --arg head "$head" --arg head_tree "$head_tree" --arg base "$base" --arg base_tree "$base_tree" \
        --arg controller "$controller" --arg control_tree "$control_tree" --arg recipe "$recipe" --arg corpus "$corpus" --arg selection "$selection" \
        --arg mode "$mode" --arg status "$result" --arg bundle "${BUSTER_REQUEST_RUNTIME_DIGEST:-}" \
        --argjson exit_status "$status" --argjson pr "$pr" --slurpfile metrics "$output/metrics.json" \
        '{version:1,key:$key,pr:$pr,group:$group,head:$head,head_tree:$head_tree,base:$base,base_tree:$base_tree,controller:$controller,control_tree:$control_tree,
          recipe:$recipe,corpus:$corpus,selection:$selection,mode:$mode,status:$status,exit_status:$exit_status,metrics:$metrics[0],
          qualification:(if $status == "complete" then "bounded native smoke passed for both binaries" else "incomplete; no performance qualification" end),
          bundle_runtime_sha256:$bundle,
          limitations:((if $bundle == "" then ["Host preparation repeats per block for this request"] else [] end) + [
            "Interrupted blocks are incomplete; no resumable transport is claimed (#2036)",
            "The shared lock excludes cooperating jobs only; process snapshots cannot rule out transient interference",
            "An informational measurement does not replace hosted correctness or certify a regression budget"])}' > "$output/record.json"
    (cd "$output" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS)
    rm -rf -- "$work"
    cat "$output/record.json"
    exit "$status"
fi

work=${BENCH_WORK:?}
program_quality_started=$SECONDS
[[ "$work" == "${RUNNER_TEMP:-/tmp}/bench-request."* && -x "$work/bench-run" && -d "$work/plan" ]]
tool="$work/bench-run"
export BENCH_PLAN_DIR="$work/plan"

test "$(uname -s)" = Linux
test "$(uname -m)" = x86_64
grep -Eq '^model name[[:space:]]*:[[:space:]]*AMD Ryzen 7 9700X([[:space:]]|$)' /proc/cpuinfo
cat /proc/loadavg > "$output/load-before.txt"
ps -eo psr,pcpu,pid,etimes,user,comm --sort=-pcpu > "$output/processes-before.txt"
test -r /var/lib/buster-9700x/owner
cat /var/lib/buster-9700x/owner > "$output/lock-owner.txt"

export BUSTER_HOST_ARCH=znver5 BUSTER_DEBUG_INFO=0 BUSTER_ORACLE_CACHE=check
# The supervisor can reap Buster's orphaned exit helper and treat its intentional SIGKILL as a block failure.
# As in native bundle qualification, keep teardown in each measured process so it cannot overlap the next sample.
export BUSTER_EXIT_HELPER=0
export BUSTER_CI_CACHE="${XDG_CACHE_HOME:-$HOME/.cache}/buster/ci"
export GITHUB_ENV="$work/setup.env" GITHUB_PATH="$work/setup.path" GITHUB_OUTPUT="$work/build.outputs"
: > "$GITHUB_ENV"
: > "$GITHUB_PATH"
: > "$GITHUB_OUTPUT"
bash "$control/tools/ci/setup-benchpress.sh"
while IFS= read -r path; do
    [[ "$path" = /* && "$path" != *$'\r'* ]]
    export PATH="$path:$PATH"
done < "$GITHUB_PATH"
while IFS='=' read -r name value; do
    case "$name" in BUSTER_CLANG_RESOURCE_DIR|LD_LIBRARY_PATH) export "$name=$value" ;; *) exit 2 ;; esac
done < "$GITHUB_ENV"
test "$(clang -dumpversion)" = 23.1.4
clang -march=znver5 -I"$control/src" -E -include "$control/src/buster/compiler/host_isa.h" -x c /dev/null -o /dev/null
{
    uname -a
    grep -m1 '^model name' /proc/cpuinfo
    grep -m1 '^microcode' /proc/cpuinfo
    clang --version
    sha256sum "$(command -v clang)" "$(command -v ld)"
    cat /sys/devices/system/cpu/cpu2/cpufreq/scaling_governor /sys/kernel/mm/transparent_hugepage/enabled
} > "$output/host.txt"

# Only fully reviewed same-repository head and protected-main base revisions passed admission. Git still verifies
# every object; neither a moving branch nor a pull-request merge ref is ever checked out here.
for commit in "$head" "$base"; do
    if ! git -C "$control" cat-file -e "$commit^{commit}" 2>/dev/null; then
        GIT_TERMINAL_PROMPT=0 timeout --kill-after=5s 60s git -C "$control" -c credential.helper= -c http.extraHeader= fetch \
            --no-tags --no-recurse-submodules --depth=1 https://github.com/buster14a/buster.git "$commit"
    fi
done
[ "$(git -C "$control" rev-parse "$head^{tree}")" = "$head_tree" ]
[ "$(git -C "$control" rev-parse "$base^{tree}")" = "$base_tree" ]
git -C "$control" worktree add --detach "$work/recipe" "$controller"
common="$work/recipe"
export GITHUB_ENV="$work/build.env"
: > "$GITHUB_ENV"
checker=false
if [ "$mode" = compare ] && grep -Fx checker "$output/groups.txt" > /dev/null; then checker=true; fi
head_root="$work/head"
if [ "${BUSTER_REQUEST_BUNDLE:-false}" = true ]; then
    builds=${BUSTER_REQUEST_RUNTIME:?}
    bash "$control/tools/ci/zen5-bundle.sh" verify-runtime "$builds" "${BUSTER_REQUEST_RUNTIME_DIGEST:?}"
    head_root="$(dirname -- "$builds")/head"
    [ "$(git -C "$head_root" rev-parse HEAD 'HEAD^{tree}')" = "$head"$'\n'"$head_tree" ]
    [ "$(git -C "$builds/base" rev-parse HEAD 'HEAD^{tree}')" = "$base"$'\n'"$base_tree" ]
    git -C "$head_root" diff --quiet HEAD --
    git -C "$builds/base" diff --quiet HEAD --
    export BUSTER_BENCHMARK_BUILDS="$builds" BUSTER_PPF_PRAGMA_ORACLE="$builds/preprocessor-pragma-oracle"
    export BUSTER_BUNDLE_RUNTIME_DIGEST=$BUSTER_REQUEST_RUNTIME_DIGEST
    BUSTER_CHECKER_PLACEMENTS=$(awk -F '\t' '$1 == "placements" {print $2}' "$builds/evidence/identity.tsv")
    export BUSTER_CHECKER_PLACEMENTS
else
    git -C "$control" worktree add --detach "$head_root" "$head"
    export AB_CHECKER="$checker" AB_TIER1=true AB_BASE_SHA="$base" PAIRED_BASE="$base" GITHUB_EVENT_NAME=workflow_dispatch
    bash "$control/tools/ci/build-benchmarks.sh" --source-root "$head_root"
    while IFS='=' read -r name value; do
        case "$name" in BUSTER_COMPILER|BUSTER_PPF_PRAGMA_ORACLE|BUSTER_BENCHMARK_BUILDS|BUSTER_CHECKER_PLACEMENTS) export "$name=$value" ;; *) exit 2 ;; esac
    done < "$GITHUB_ENV"
    builds=${BUSTER_BENCHMARK_BUILDS:?}
    printf '%s\n' "$builds" > "$work/build-directory"
fi
export PAIRED_BASE="$base" GITHUB_EVENT_NAME=workflow_dispatch
head_binary=$(realpath -- "$head_root/build/compiler")
base_binary=$(realpath -- "$builds/base/build/compiler")
[[ "$head_binary" == "$head_root/"* && "$base_binary" == "$builds/base/"* ]]
test -x "$head_binary"
test -x "$base_binary"
[ "$(git -C "$builds/base" rev-parse HEAD)" = "$base" ]
# A candidate cannot supply its own measurement collector. The protected-main base runs time-runs, using the
# controller's exact protocol source. A collector revision mismatch is an explicit unsupported case.
git -C "$control" diff --exit-code "$base" "$controller" -- src/buster/compiler/profile.c src/buster/compiler/profile_order.h
if [ "$mode" = compare ]; then
    # Changed benchmark definitions are different experiments. Preserve receipts, but do not infer a code effect
    # from a workload or timing-harness edit. Compiler implementation changes remain the intended comparison.
    git -C "$control" diff --exit-code "$base" "$head" -- 'src/buster/compiler/*benchmark*.c' 'src/buster/compiler/*measure*.c' \
        src/buster/compiler/profile.c src/buster/compiler/profile_order.h
fi
{
    printf 'head\t%s\nhead_tree\t%s\nbase\t%s\nbase_tree\t%s\ncontroller\t%s\ncontrol_tree\t%s\n' "$head" "$head_tree" "$base" "$base_tree" "$controller" "$control_tree"
    printf 'head_binary\t%s\nbase_binary\t%s\n' "$(hash < "$head_binary")" "$(hash < "$base_binary")"
    printf 'head_config\t%s\n' "$(bash "$control/tools/ci/build-benchmarks.sh" --source-root "$head_root" config-id "$head")"
    printf 'base_config\t%s\n' "$(bash "$control/tools/ci/build-benchmarks.sh" --source-root "$head_root" config-id "$base")"
    printf 'collector\t%s\nrecipe\t%s\ncorpus\t%s\n' "$base" "$recipe" "$corpus"
    printf 'exit_helper\t%s\n' "$BUSTER_EXIT_HELPER"
} > "$output/receipts.tsv"

mkdir -p "$common/build"
if [ "${BUSTER_REQUEST_BUNDLE:-false}" = true ]; then
    export BUSTER_CORPUS="$builds/corpus" BUSTER_MEASUREMENT_CORPUS="$builds/corpus"
    cp -a -- "$head_root/build/c-testsuite" "$head_root/build/sqlite" "$head_root/build/raddebugger" "$common/build/"
else
    export BUSTER_CORPUS="$work/corpus"
    bash "$control/tools/ci/fetch-corpus.sh" "$BUSTER_CORPUS"
    bash "$control/tools/ci/tree-manifest.sh" write "$BUSTER_CORPUS"
    bash "$control/tools/ci/fetch-c-testsuite.sh" "$common/build/c-testsuite"
    bash "$control/tools/ci/fetch-sqlite.sh" "$common/build/sqlite"
fi
cp "$head_root/build/predefines.h" "$common/build/predefines.h"
for side in head base; do
    binary=$head_binary
    if [ "$side" = base ]; then binary=$base_binary; fi
    (
        cd "$common"
        export BUSTER_COMPILER="$binary"
        timeout --kill-after=5s 180s taskset -c 0-7 "$binary" parallel --github --jobs 8 --timeout 90 < "$control/tools/ci/znver5-smoke.tests"
    ) > "$output/smoke-$side.txt" 2>&1
done

export BENCH_COMMON_CWD="$common" BENCH_HEAD_BINARY="$head_binary" BENCH_BASE_BINARY="$base_binary"
export GITHUB_STEP_SUMMARY="$output/recipe-summary.md"
cc -std=c17 -O2 -Wall -Wextra -Werror "$control/tools/ci/bench-run-observe.c" -lm -o "$work/bench-run-observe"
printf '[]\n' > "$output/metrics.json"
rounds=3
if [ "$mode" = full ]; then rounds=1; fi
while IFS= read -r group; do
    [[ "$group" =~ ^[a-z0-9_-]+$ && -f "$BENCH_PLAN_DIR/$group.sh" ]]
    group_output="$output/$group"
    export BENCH_RECIPE="$BENCH_PLAN_DIR/$group.sh" BENCH_LOG_DIRECTORY="$group_output/logs"
    mkdir -p "$BENCH_LOG_DIRECTORY"
    for side in main head main-again; do
        wrapper="$work/wrapper-$side"
        {
            printf '#!/usr/bin/env bash\nset -euo pipefail\n'
            if [ "$side" = head ]; then printf 'binary=${BENCH_HEAD_BINARY:?}\n'; else printf 'binary=${BENCH_BASE_BINARY:?}\n'; fi
            printf 'cd -- "${BENCH_COMMON_CWD:?}"\nln -sf -- "$binary" build/compiler\nexport BUSTER_COMPILER="$binary"\n'
            printf 'run_dir=$(mktemp -d "${BENCH_LOG_DIRECTORY:?}/%s.XXXXXXXX")\n' "$side"
            printf 'export RUNNER_TEMP="$run_dir" GITHUB_STEP_SUMMARY="$run_dir/summary.md"\n'
            printf 'exec bash --noprofile --norc "${BENCH_RECIPE:?}" > "$run_dir/stdout.txt" 2>&1\n'
        } > "$wrapper"
        chmod 700 "$wrapper"
    done
    measured=(--build head "$work/wrapper-head")
    if [ "$mode" = compare ]; then
        measured=(--build main "$work/wrapper-main" --build head "$work/wrapper-head" --build main-again "$work/wrapper-main-again")
    fi
    status=0
    # The report takes each recipe's wall time alone, so the collector opens no counters (--uncounted): counters it
    # inherited to every process of the recipe would leave too few of the 9700X's five free ones to a step that counts
    # processes of its own, as measure-tier1-rows does a program that counts itself (#1432).
    (
        cd "$common"
        "$work/bench-run-observe" "$group_output/strays.txt" -- \
            "$base_binary" time-runs --uncounted --runs "$rounds" --warmups 1 "${measured[@]}" --list
    ) > "$group_output/timing.txt" 2>&1 || status=$?
    "$tool" report --mode "$mode" --rounds "$rounds" --timing "$group_output/timing.txt" > "$group_output/metric.json" || status=1
    jq --arg group "$group" --arg sha "$(hash < "$group_output/timing.txt")" --argjson bytes "$(stat -c %s "$group_output/timing.txt")" \
        '. + {group:$group,timing_path:($group + "/timing.txt"),timing_sha256:$sha,timing_bytes:$bytes}' \
        "$group_output/metric.json" > "$group_output/metric.tmp"
    mv "$group_output/metric.tmp" "$group_output/metric.json"
    jq --slurpfile metric "$group_output/metric.json" '. + [$metric[0]]' "$output/metrics.json" > "$output/metrics.tmp"
    mv "$output/metrics.tmp" "$output/metrics.json"
    if [ "$status" -ne 0 ]; then exit "$status"; fi
done < "$output/groups.txt"

if [ -f "$BENCH_PLAN_DIR/program-quality-block.txt" ] && [ "$(cat "$BENCH_PLAN_DIR/program-quality-block.txt")" = "$block" ]; then
    # The complete comparison retains its existing 18-minute supervisor. Use
    # only the remaining budget after legacy measurements and before cleanup.
    remaining=$(( (1080 - (SECONDS - program_quality_started) - 45) * 1000 ))
    if [ "$remaining" -lt 0 ]; then remaining=0; fi
    PROGRAM_QUALITY_BASE="$base" GITHUB_SHA="$head" PROGRAM_QUALITY_HEAD_ROOT="$head_root" \
        PROGRAM_QUALITY_HOST="$(hash < "$output/host.txt")" PROGRAM_QUALITY_REMAINING_MS="$remaining" \
        PROGRAM_QUALITY_OUTPUT="$output/program-quality" PROGRAM_QUALITY_PROFILE=targeted \
        "$work/bench-run-observe" "$output/program-quality-strays.txt" -- bash "$control/tools/ci/program-quality.sh" capture \
        > "$output/program-quality.log" 2>&1 || true
fi

if [ "$checker" = true ]; then
    export BUSTER_PAIRED_CONTROL_ROOT="$control" BUSTER_PAIRED_HEAD_ROOT="$head_root" BUSTER_PAIRED_COLLECTOR="$base_binary" BUSTER_PAIRED_COLLECTOR_REVISION="$base"
    export BUSTER_PAIRED_OUTPUT="$output/paired-checker" PAIRED_HOST="$(hash < "$output/host.txt")" GITHUB_SHA="$head"
    (
        cd "$common"
        "$work/bench-run-observe" "$output/paired-checker-strays.txt" -- bash "$control/tools/ci/paired-checker.sh"
    ) > "$output/paired-checker.log" 2>&1
    cc -std=c17 -D_GNU_SOURCE -O2 "$control/tools/performance/paired.c" -lm -o "$work/paired"
    # This calibrated report has its own identity, A/A control, independent layout units and declared budget.
    # A non-pass is data, never a successful qualification. Keep its exact verdict apart from generic recipe wall.
    "$work/paired" report "$control/tools/performance/plans/checker-sqlite.json" "$output/paired-checker/manifest.bmf.json" \
        > "$output/paired-verdict.json" || test -s "$output/paired-verdict.json"
fi
if { [ "$mode" = compare ] || { [ "$mode" = named ] && [ "$(request_value selector)" = compile_time ]; }; } &&
    grep -Fxq compile_time "$output/groups.txt" && [ "$((SECONDS - program_quality_started))" -le 935 ]; then
    # Keep the existing per-request job ceiling. The targeted profile owns
    # one matched set of observations for each of its two one-core recipes.
    mkdir "$work/portfolio"
    BUSTER_PORTFOLIO_HOST="$(hash < "$output/host.txt")" \
        timeout --kill-after=12s 120s "$work/build-budget" build \
        bash "$control/tools/ci/compiler-portfolio-profile.sh" run targeted 1 \
            "$builds/base" "$head_root" "$BUSTER_CORPUS" "$work/portfolio" "$output/compiler-portfolio" \
        > "$output/compiler-portfolio.log" 2>&1 || true
fi

if [ "${BUSTER_REQUEST_BUNDLE:-false}" = true ]; then
    bash "$control/tools/ci/zen5-bundle.sh" verify-runtime "$builds" "$BUSTER_REQUEST_RUNTIME_DIGEST"
else
    bash "$control/tools/ci/tree-manifest.sh" check "$BUSTER_CORPUS"
fi
test "$(awk -F '\t' '$1 == "head_binary" {print $2}' "$output/receipts.tsv")" = "$(hash < "$head_binary")"
test "$(awk -F '\t' '$1 == "base_binary" {print $2}' "$output/receipts.tsv")" = "$(hash < "$base_binary")"
test -z "$(git -C "$common" status --porcelain --untracked-files=no)"
cat /proc/loadavg > "$output/load-after.txt"
ps -eo psr,pcpu,pid,etimes,user,comm --sort=-pcpu > "$output/processes-after.txt"
