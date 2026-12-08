#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Git, artifact and environment transport for campaign.c. The runner hook owns
# the machine lock; this script never acquires or releases that lock.
set -euo pipefail
controller=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
action=${1:?usage: campaign.sh prepare-tree|save|begin BLOCK|finish BLOCK OUTCOMES|collect DIRECTORY|portfolio-environment}
job_temp=${RUNNER_TEMP:?}
corpus_digest=391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd

hash()
{
    sha256sum | cut -d' ' -f1
}

publish()
{
    local temporary=$1 destination=$2
    if [ -e "$destination" ]; then
        cmp -- "$temporary" "$destination"
        rm -- "$temporary"
    else
        # A competing publication never replaces a different immutable value.
        ln -- "$temporary" "$destination"
        rm -- "$temporary"
    fi
}

output()
{
    [[ "$2" != *$'\n'* && "$2" != *$'\r'* ]]
    printf '%s=%s\n' "$1" "$2" >> "${GITHUB_OUTPUT:?}"
}

environment()
{
    [[ "$2" != *$'\n'* && "$2" != *$'\r'* ]]
    printf '%s=%s\n' "$1" "$2" >> "${GITHUB_ENV:?}"
}

compile_tool()
{
    local destination=$1
    cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -pthread \
        "$controller/tools/ci/campaign.c" -lm -o "$destination"
}

source_entries()
{
    (
        cd "$tree"
        local entry
        for entry in src tests examples tools cmake .github .githooks; do
            if [ -e "$entry" ]; then find "$entry" -printf '%y\t%p\t%l\0'; fi
        done
        for entry in build/c-testsuite build/sqlite build/raddebugger; do
            if [ -d "$entry" ]; then
                find "$entry" -name .git -prune -o -printf '%y\t%p\t%l\0'
            fi
        done
    ) | LC_ALL=C sort -z
}

check_source()
{
    local current
    current=$(mktemp)
    local valid=true
    source_entries > "$current" || valid=false
    cmp -s "$current" "$directory/source.entries" || valid=false
    (cd "$tree" && sha256sum --check --status "$directory/source.sha256") || valid=false
    rm -f "$current"
    test "$valid" = true
}

load_prepared()
{
    directory=${BUSTER_CAMPAIGN_DIRECTORY:?}
    [[ "$directory" = /* && ! -L "$directory" && -d "$directory" ]]
    prepared="$directory/prepared.json"
    contract="$directory/contract.json"
    test -f "$directory/prepared.complete"
    test -f "$prepared"
    test -f "$contract"
    test "$(cat "$directory/prepared.complete")" = "$(hash < "$directory/prepared.sha256")"
    (cd "$directory" && sha256sum --check --status prepared.sha256)
    campaign=$(hash < "$contract")
    if [ -n "${BUSTER_CAMPAIGN_ID:-}" ]; then test "$campaign" = "$BUSTER_CAMPAIGN_ID"; fi
    test "$(jq -r .campaign "$prepared")" = "$campaign"
    cmp <(jq -S '{host,native,environment}' "$prepared") "$directory/environment.json"
    # Verify the executable that will validate later steps before invoking it.
    # The contract also binds the saved environment/host and source manifest.
    if [ "${1:-verify}" = verify ]; then
        jq -r '.inputs[] | "\(.sha256)  \(.path)"' "$contract" | sha256sum --check --status
    fi
    tree=$(jq -er .tree "$prepared")
    test "$tree" = "$directory/tree"
    if [ "${1:-verify}" = verify ]; then
        test "$(git -C "$tree" rev-parse HEAD)" = "$(jq -r .source "$contract")"
        check_source
        check_bundle
    fi
    # Runtime binaries and plans are hashed again by campaign.c before and
    # after each case. The source and corpus closure is checked per block.
}

check_corpus()
{
    # Reuse the frozen archive's exact file hashes, counts and kinds without
    # downloading or modifying the shared input while a block is running.
    bash "$controller/tools/ci/fetch-corpus.sh" --verify "$1"
}

check_bundle()
{
    local digest builds
    digest=$(jq -r '.environment.BUSTER_BUNDLE_RUNTIME_DIGEST // empty' "$prepared")
    if [ -n "$digest" ]; then
        builds=$(jq -er .environment.BUSTER_BENCHMARK_BUILDS "$prepared")
        bash "$controller/tools/ci/zen5-bundle.sh" verify-runtime "$builds" "$digest"
    fi
}

check_campaign_corpus()
{
    check_corpus "$(jq -r .environment.BUSTER_CORPUS "$prepared")"
    if [ -z "$(jq -r '.environment.BUSTER_BUNDLE_RUNTIME_DIGEST // empty' "$prepared")" ]; then
        check_corpus /var/lib/buster-9700x/corpora/preprocessor-391e729af658
    fi
}

export_environment()
{
    local key value
    while IFS=$'\t' read -r key value; do
        [[ "$key" =~ ^BUSTER_[A-Z_]+$ ]]
        environment "$key" "$value"
    done < <(jq -r '.environment | to_entries[] | [.key,.value] | @tsv' "$prepared")
    environment BUSTER_CAMPAIGN_DIRECTORY "$directory"
    environment BUSTER_CAMPAIGN_TREE "$tree"
    environment BUSTER_CAMPAIGN_ID "$campaign"
    environment BUSTER_CAMPAIGN_TOOL "$directory/campaign"
}

latest_artifact()
{
    local directory=$1 prefix=$2 candidate name number latest='' highest=0
    local current=${GITHUB_RUN_ATTEMPT:?}
    [[ "$current" =~ ^[1-9][0-9]{0,8}$ ]] || return 1
    # download-artifact is scoped to the current workflow run. Failed-job
    # reruns retain successful earlier jobs' artifacts, so choose the latest
    # numeric attempt of each item, then verify its immutable campaign below.
    for candidate in "$directory/$prefix"*; do
        [ -d "$candidate" ] && [ ! -L "$candidate" ] || return 1
        name=${candidate##*/}
        number=${name#"$prefix"}
        [[ "$number" =~ ^[1-9][0-9]{0,8}$ ]] || return 1
        [ "$number" -le "$current" ] || return 1
        if [ "$number" -gt "$highest" ]; then latest=$candidate; highest=$number; fi
    done
    if [ -n "$latest" ]; then printf '%s\n' "$latest"; else return 1; fi
}

verify_preparation_artifact()
{
    local preparation=$1 report=$2 digest prepared_digest environment_digest
    cp -- "$preparation/contract.json" "$preparation/prepared.json" "$report/" || return 1
    digest=$(hash < "$report/contract.json") || return 1
    prepared_digest=$(jq -er .campaign "$report/prepared.json") || return 1
    [ "$digest" = "$prepared_digest" ] || return 1
    [ -z "${BUSTER_CAMPAIGN_ID:-}" ] || [ "$digest" = "$BUSTER_CAMPAIGN_ID" ] || return 1
    environment_digest=$(jq -er '.inputs[] | select(.path|endswith("/environment.json")) | .sha256' "$report/contract.json") || return 1
    [ "$(hash < "$preparation/environment.json")" = "$environment_digest" ] || return 1
    jq -S '{host,native,environment}' "$report/prepared.json" > "$report/environment.json" || return 1
    cmp "$report/environment.json" "$preparation/environment.json"
}

case "$action" in
prepare-tree)
    [ "$#" -eq 1 ]
    cd "$controller"
    source=$(git rev-parse HEAD)
    test "$source" = "${GITHUB_SHA:?}"
    request=${BUSTER_CAMPAIGN_REQUEST:-}
    nightly=${BUSTER_NIGHTLY_REQUEST:-}
    cycle=
    if [[ "${BUSTER_CAMPAIGN_PURPOSE:-}" = backlog || "${BUSTER_CAMPAIGN_PURPOSE:-}" = snapshot ]] &&
        [[ "$nightly" =~ ^([0-9]{8})\.[0-9]+\.[0-9]+\.(admit|defer)$ ]]; then
        cycle=${BASH_REMATCH[1]}
        # A retry dispatched by the existing planner continues this exact
        # first-parent state within the same calendar cycle. A new snapshot
        # date or pin is a different campaign, even when its source repeats.
        if [ -z "$request" ]; then
            request="nightly:$cycle:$BUSTER_CAMPAIGN_PURPOSE:$source:${BUSTER_CAMPAIGN_SNAPSHOT:-}"
        fi
    fi
    request=${request:-${GITHUB_RUN_ID:?}}
    [[ -n "$request" && ${#request} -le 256 && "$request" != *$'\n'* && "$request" != *$'\r'* ]]
    key=$(printf '%s\n%s\n' "${GITHUB_REPOSITORY:?}" "$request" | hash)
    directory="${BUSTER_CI_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/buster/ci}/campaigns-v1/$key"
    mkdir -p -m 700 "$directory"
    test ! -L "$directory"
    exec 9>"$directory/preparation.lock"
    flock 9
    selector=${BUSTER_CAMPAIGN_SELECTOR:-}
    if [ -z "$selector" ]; then selector='{}'; fi
    selector=$(printf '%s\n' "$selector" | jq -Sc .)
    native_mode=${BUSTER_CAMPAIGN_NATIVE_MODE:?}
    [[ "$native_mode" = full || "$native_mode" = smoke ]]
    recipe=$(git ls-tree -rz HEAD -- tools/ci tools/performance .github/workflows/9700x.yml | hash)
    config=$(bash tools/ci/build-benchmarks.sh config-id "$source")
    jq -S -n --arg request "$key" --arg source "$source" --arg base "${PAIRED_BASE:-}" \
        --arg program_base "${PROGRAM_QUALITY_BASE:-}" --arg purpose "${BUSTER_CAMPAIGN_PURPOSE:-full}" --arg snapshot "${BUSTER_CAMPAIGN_SNAPSHOT:-}" \
        --arg measure "${MEASURE:-all}" --arg recipe "$recipe" --arg config "$config" \
        --argjson selector "$selector" --arg native_mode "$native_mode" --arg cycle "$cycle" --arg bundle "${BUSTER_CAMPAIGN_BUNDLE:-}" \
        '{version:1,request:$request,source:$source,base:$base,program_base:$program_base,purpose:$purpose,snapshot:$snapshot,
          measure:$measure,recipe:$recipe,config:$config,selector:$selector,native_mode:$native_mode,cycle:$cycle,
          host_arch:"znver5",debug_info:"0"} + (if $bundle == "yes" then {measurement_bundle:"hosted"} else {} end)' > "$directory/specification.tmp"
    publish "$directory/specification.tmp" "$directory/specification.json"
    environment BUSTER_CAMPAIGN_DIRECTORY "$directory"
    environment BUSTER_CAMPAIGN_TREE "$directory/tree"
    if [ -f "$directory/prepared.complete" ]; then
        export BUSTER_CAMPAIGN_DIRECTORY=$directory
        load_prepared
        export_environment
        output prepare false
    else
        # An interrupted preparation has no measurements to reuse. Preserve
        # it as an unsuccessful attempt, then build one clean source copy.
        if [ -e "$directory/tree" ] || [ -e "$directory/prepared.json" ] || [ -e "$directory/state" ]; then
            # A missing marker after any accepted block is damage, not an
            # unfinished preparation. Never erase accepted evidence to retry.
            if [ -d "$directory/state/blocks" ] &&
                [ -n "$(find "$directory/state/blocks" -name complete.json -type f -print -quit)" ]; then
                echo 'campaign: preparation marker missing after accepted evidence' >&2
                exit 1
            fi
            mkdir -p "$directory/preparations"
            old=$(mktemp -d "$directory/preparations/incomplete.XXXXXXXX")
            for provisional in tree prepare-tmp bundle-runtime state contract.json contract.tmp prepared.json prepared.tmp \
                prepared.sha256 prepared.sha256.tmp source.sha256 source.entries environment.json inputs.json inputs.jsonl \
                blocks.json campaign paired preparation.started prepared.complete.tmp; do
                if [ -e "$directory/$provisional" ]; then mv "$directory/$provisional" "$old/$provisional"; fi
            done
        fi
        git clone --quiet --no-hardlinks --no-checkout --template= "$controller" "$directory/tree"
        git -C "$directory/tree" remote set-url origin https://github.com/buster14a/buster.git
        git -C "$directory/tree" checkout --quiet --detach "$source"
        mkdir -p "$directory/prepare-tmp"
        date +%s > "$directory/preparation.started"
        output prepare true
    fi
    output directory "$directory"
    ;;
save)
    [ "$#" -eq 1 ]
    directory=${BUSTER_CAMPAIGN_DIRECTORY:?}
    tree="$directory/tree"
    exec 9>"$directory/preparation.lock"
    flock 9
    if [ ! -f "$directory/prepared.complete" ]; then
        test "${BUSTER_CAMPAIGN_NATIVE:?}" = passed
        test -n "${BUSTER_CAMPAIGN_HOST:?}"
        test "${BUSTER_CAMPAIGN_NATIVE_MODE:?}" = "$(jq -r .native_mode "$directory/specification.json")"
        cd "$tree"
        test "$(git rev-parse HEAD)" = "${GITHUB_SHA:?}"
        git diff --exit-code HEAD --
        bundle_digest=${BUSTER_BUNDLE_RUNTIME_DIGEST:-}
        {
            git ls-files -z
            for checkout in build/c-testsuite build/sqlite build/raddebugger; do
                test -d "$checkout"
                if [ -n "$bundle_digest" ]; then
                    find "$checkout" -type f -print0 | LC_ALL=C sort -z
                else
                    while IFS= read -r -d '' file; do printf '%s/%s\0' "$checkout" "$file"; done \
                        < <(git -C "$checkout" ls-files -z)
                fi
            done
        } | xargs -0 sha256sum > "$directory/source.sha256"
        source_entries > "$directory/source.entries"
        compile_tool "$directory/campaign"
        cc -std=c17 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror \
            tools/performance/paired.c -lm -o "$directory/paired"
        check_corpus "${BUSTER_CORPUS:?}"
        canonical=/var/lib/buster-9700x/corpora/preprocessor-391e729af658
        # Most historical measurement recipes deliberately use this frozen
        # absolute corpus. Bind and verify the actual input they will read.
        if [ -n "$bundle_digest" ]; then
            canonical=$BUSTER_CORPUS
            bash "$controller/tools/ci/zen5-bundle.sh" verify-runtime "$BUSTER_BENCHMARK_BUILDS" "$bundle_digest"
        else
            check_corpus "$canonical"
        fi
        jq -S -n --arg host "$BUSTER_CAMPAIGN_HOST" --arg native_mode "$BUSTER_CAMPAIGN_NATIVE_MODE" \
            --arg compiler "$BUSTER_COMPILER" --arg oracle "$BUSTER_PPF_PRAGMA_ORACLE" \
            --arg ab "$BUSTER_BENCHMARK_BUILDS" --arg placements "$BUSTER_CHECKER_PLACEMENTS" \
            --arg corpus "$BUSTER_CORPUS" --arg reader "$directory/paired" --arg bundle "$bundle_digest" \
            '{host:$host,native:"passed",environment:{BUSTER_COMPILER:$compiler,
              BUSTER_PPF_PRAGMA_ORACLE:$oracle,BUSTER_BENCHMARK_BUILDS:$ab,
              BUSTER_CHECKER_PLACEMENTS:$placements,BUSTER_CORPUS:$corpus,BUSTER_PAIRED_READER:$reader,
              BUSTER_CAMPAIGN_NATIVE_MODE:$native_mode}} |
              if $bundle != "" then .environment += {BUSTER_BUNDLE_RUNTIME_DIGEST:$bundle,BUSTER_MEASUREMENT_CORPUS:$corpus} else . end' \
            > "$directory/environment.json"
        # Existing recipes invoke the published hard-link path and read the
        # generated predefines, not only the configuration's native binary.
        # Bind both names: replacing build/compiler must not leave the saved
        # configuration binary's unchanged digest as misleading evidence.
        files=("${BUSTER_COMPILER:?}" "$tree/build/compiler" "$tree/build/predefines.h"
               "${BUSTER_PPF_PRAGMA_ORACLE:?}" "$directory/campaign" "$directory/paired"
               "$directory/source.sha256" "$directory/source.entries" "$directory/specification.json" "$directory/environment.json"
               tools/performance/plans/checker-sqlite.json
               "$BUSTER_CORPUS/provenance/gnu17-pinned-predefines.txt" "$BUSTER_CORPUS/sqlite/sqlite3.c"
               "$canonical/provenance/gnu17-pinned-predefines.txt" "$canonical/sqlite/sqlite3.c")
        for tool in clang ld gcc tcc perf; do files+=("$(command -v "$tool")"); done
        ab=${BUSTER_BENCHMARK_BUILDS:?}
        if [ -n "$bundle_digest" ]; then files+=("$ab/runtime.sha256"); fi
        if [ -f "$ab/base/build/compiler" ]; then files+=("$ab/base/build/compiler"); fi
        if [ "${BUSTER_CHECKER_PLACEMENTS:?}" != none ]; then
            for side in main head; do
                for binary in "$ab/$side"/compiler-*; do files+=("$binary"); done
            done
        fi
        : > "$directory/inputs.jsonl"
        for file in "${files[@]}"; do
            path=$(readlink -f -- "$file")
            test -f "$path"
            digest=$(hash < "$path")
            jq -cn --arg path "$path" --arg sha256 "$digest" '{path:$path,sha256:$sha256}' >> "$directory/inputs.jsonl"
        done
        jq -s 'unique_by(.path)' "$directory/inputs.jsonl" > "$directory/inputs.json"
        # The inventory is data; campaign.c validates every bound and unique
        # case/block identity. No selector drops cases from the fixed contract.
        jq -Rn '[inputs | select(startswith("#") | not) | select(length>0) | split("\t") |
                   {id:.[0],seconds:(.[1]|tonumber),case:.[2]}] |
                 group_by(.id) | map({id:.[0].id,seconds:.[0].seconds,cases:map(.case)})' \
            < tools/ci/campaign-inventory.tsv > "$directory/blocks.json"
        bound=1500
        if [ "${BUSTER_CAMPAIGN_PURPOSE:-full}" = backlog ]; then bound=1200; fi
        jq -S --arg corpus "$corpus_digest" --argjson bound "$bound" \
            --slurpfile inputs "$directory/inputs.json" --slurpfile blocks "$directory/blocks.json" \
            '{version:1,request,source,base,harness:.recipe,corpus:$corpus,config:.config,
              campaign_seconds:$bound,inputs:$inputs[0],blocks:$blocks[0]}' \
            "$directory/specification.json" > "$directory/contract.tmp"
        publish "$directory/contract.tmp" "$directory/contract.json"
        campaign=$(hash < "$directory/contract.json")
        "$directory/campaign" init "$directory/contract.json" "$directory/state"
        preparation_seconds=$(( $(date +%s) - $(cat "$directory/preparation.started") ))
        jq -S --arg campaign "$campaign" --arg tree "$tree" --argjson seconds "$preparation_seconds" \
            '. + {version:1,campaign:$campaign,tree:$tree,preparation_seconds:$seconds}' \
            "$directory/environment.json" > "$directory/prepared.tmp"
        publish "$directory/prepared.tmp" "$directory/prepared.json"
        (cd "$directory" && sha256sum contract.json prepared.json source.sha256 source.entries specification.json environment.json) > "$directory/prepared.sha256.tmp"
        publish "$directory/prepared.sha256.tmp" "$directory/prepared.sha256"
        # A final atomic marker is the only publication point. In particular,
        # prepared.json without this marker is an interrupted preparation.
        sync -f "$directory"
        hash < "$directory/prepared.sha256" > "$directory/prepared.complete.tmp"
        sync -d "$directory/prepared.complete.tmp"
        publish "$directory/prepared.complete.tmp" "$directory/prepared.complete"
        sync -f "$directory"
    fi
    load_prepared
    test "$(jq -r .host "$prepared")" = "${BUSTER_CAMPAIGN_HOST:?}"
    export_environment
    # GitHub starts the job timer before the runner hook, which may wait up to ten minutes for the shared lock.
    # The ledger still limits measurement time from campaign begin, after the hook has acquired the lock.
    matrix=$(jq -c --argjson lock_wait_minutes 10 \
        '{include:[.blocks[] | {block:.id,seconds,minutes:((.seconds/60|ceil)+2+$lock_wait_minutes)}]}' "$contract")
    output directory "$directory"
    output campaign "$campaign"
    output matrix "$matrix"
    output native passed
    mkdir -p "$job_temp/campaign-prepare"
    cp "$contract" "$prepared" "$directory/prepared.sha256" "$directory/specification.json" \
        "$directory/environment.json" "$job_temp/campaign-prepare/"
    if [ -d "$directory/bundle-runtime/evidence" ]; then
        cp -a -- "$directory/bundle-runtime/evidence" "$job_temp/campaign-prepare/bundle"
        cp -- "$directory/bundle-runtime/provenance/ownership" "$job_temp/campaign-prepare/bundle/head-ownership"
    fi
    ;;
portfolio-environment)
    [ "$#" -eq 1 ]
    load_prepared
    test "$(jq -er .source "$contract")" = "${GITHUB_SHA:?}"
    test "$(jq -er .base "$contract")" = "${PAIRED_BASE:?}"
    builds=$(jq -er .environment.BUSTER_BENCHMARK_BUILDS "$prepared")
    test "$(git -C "$builds/base" rev-parse HEAD)" = "$PAIRED_BASE"
    test -x "$builds/base/build/compiler"
    export_environment
    environment BUSTER_PORTFOLIO_BASE_TREE "$builds/base"
    environment BUSTER_PORTFOLIO_HOST "$(jq -er .host "$prepared" | hash)"
    ;;
begin)
    [ "$#" -eq 2 ]
    block=$2
    load_prepared
    test "$(jq -r .host "$prepared")" = "${BUSTER_CAMPAIGN_HOST:?}"
    check_campaign_corpus
    attempt="${GITHUB_RUN_ID:?}-${GITHUB_RUN_ATTEMPT:?}"
    export_environment
    environment BUSTER_CAMPAIGN_BLOCK "$block"
    environment BUSTER_CAMPAIGN_ATTEMPT "$attempt"
    temporary="$directory/attempt-tmp/$block/$attempt"
    mkdir -p "$temporary"
    environment BUSTER_CAMPAIGN_TEMP "$temporary"
    "$directory/campaign" begin "$contract" "$directory/state" "$block" "$attempt" | tee -a "${GITHUB_OUTPUT:?}"
    ;;
finish)
    [ "$#" -eq 3 ]
    block=$2
    # Even a failed window or setup must leave an explicit block artifact.
    # Never make that failure a completed record merely because no case ran.
    destination="$job_temp/campaign-block"
    mkdir -p "$destination"
    printf '%s\n' "$3" > "$destination/outcomes.json"
    jq -n --arg block "$block" --arg window "${BUSTER_CAMPAIGN_WINDOW:-unknown}" \
        --arg run "${GITHUB_RUN_ID:?}" --arg attempt "${GITHUB_RUN_ATTEMPT:?}" \
        '{block:$block,window:$window,run:$run,attempt:$attempt}' > "$destination/job.json"
    load_prepared metadata
    cp "$contract" "$prepared" "$destination/"
    attempt="${GITHUB_RUN_ID:?}-${GITHUB_RUN_ATTEMPT:?}"
    result=0
    if [ "${BUSTER_CAMPAIGN_WINDOW:-}" = closed ] ||
        ! jq -r '.inputs[] | "\(.sha256)  \(.path)"' "$contract" | sha256sum --check --status ||
        ! check_source ||
        ! check_bundle || ! check_campaign_corpus; then
        result=1
    else
        "$directory/campaign" finish "$contract" "$directory/state" "$block" "$attempt" "$destination/outcomes.json" || result=$?
    fi
    # Each artifact contains one block. The hosted collector checks every
    # contract before combining these trees, so downloads cannot overwrite a
    # conflicting identity unnoticed.
    mkdir -p "$destination/state/blocks"
    cp "$directory/state/contract.json" "$destination/state/"
    if [ -d "$directory/state/blocks/$block" ]; then cp -a "$directory/state/blocks/$block" "$destination/state/blocks/"; fi
    if [ -d "$directory/attempt-tmp/$block" ]; then
        cp -a "$directory/attempt-tmp/$block" "$destination/raw"
    fi
    exit "$result"
    ;;
collect)
    [ "$#" -eq 2 ]
    evidence=$2
    report="$job_temp/campaign-report"
    mkdir "$report"
    output paired false
    shopt -s nullglob
    preparation_error=
    if ! preparation=$(latest_artifact "$evidence" campaign-prepare-); then
        preparation_error='missing or ambiguous preparation artifact'
    elif ! verify_preparation_artifact "$preparation" "$report"; then
        preparation_error='unverifiable preparation artifact'
    else
        mkdir -p "$report/state/blocks"
        compile_tool "$report/campaign"
        if ! "$report/campaign" init "$report/contract.json" "$report/state"; then
            preparation_error='unverifiable preparation artifact'
        fi
    fi
    if [ -n "$preparation_error" ]; then
        jq -n --arg preparation_result "${BUSTER_CAMPAIGN_PREPARE_RESULT:-unknown}" --arg reason "$preparation_error" \
            '{version:1,status:"incomplete",complete:false,completed_blocks:0,blocks:[],
              preparation_result:$preparation_result,reason:$reason}' |
            tee "$report/report.json"
        exit 1
    fi
    complete=true
    while IFS= read -r block; do
        if ! artifact=$(latest_artifact "$evidence" "campaign-block-$block-"); then
            printf 'Block %s has missing or ambiguous attempt artifacts.\n' "$block" | tee -a "$report/errors.txt" >&2
            complete=false
        else
            if [ -f "$artifact/job.json" ] && [ "$(jq -r .window "$artifact/job.json")" = closed ]; then
                output window closed
                complete=false
            fi
            if cmp -s "$report/contract.json" "$artifact/contract.json" &&
                cmp -s "$report/prepared.json" "$artifact/prepared.json" && [ -d "$artifact/state/blocks/$block" ]; then
                cp -a "$artifact/state/blocks/$block" "$report/state/blocks/"
            else
                printf 'Block %s has missing or incompatible evidence.\n' "$block" | tee -a "$report/errors.txt" >&2
                complete=false
            fi
        fi
    done < <(jq -r '.blocks[].id' "$report/contract.json")
    "$report/campaign" report "$report/contract.json" "$report/state" | tee "$report/report.json" || complete=false
    # A complete receipt set cannot excuse a cancelled or failed hardware job.
    if [ "${BUSTER_CAMPAIGN_PREPARE_RESULT:-success}" != success ] ||
        [ "${BUSTER_CAMPAIGN_BLOCKS_RESULT:-success}" != success ]; then complete=false; fi
    paired_log=''
    if [ "$complete" = true ] && jq -e '.blocks[] | select(.id=="paired" and .executed_cases>0)' "$report/report.json" > /dev/null; then
        attempt=$(jq -er '.blocks[] | select(.id=="paired") | .attempt' "$report/report.json")
        paired_log="$report/state/blocks/paired/attempts/$attempt/c050.log"
    fi
    # A pair of different build recipes (#4476) has no observations: its log says so instead, and the hosted record
    # gives the paired verdict as incomplete.
    if [ -n "$paired_log" ] && ! { [ "$(grep -c '^BUSTER_PAIRED_INCOMPARABLE ' "$paired_log")" -eq 1 ] &&
        [ "$(grep -c '^BUSTER_PAIRED_RESOURCE ' "$paired_log")" -eq 0 ]; }; then
        artifact=$(latest_artifact "$evidence" campaign-block-paired-)
        raw="$artifact/raw/$attempt/paired-checker"
        log=$paired_log
        test "$(grep -c '^BUSTER_PAIRED_RESOURCE ' "$log")" -eq 1
        read -r tag manifest_digest observations_digest < <(grep '^BUSTER_PAIRED_RESOURCE ' "$log")
        test "$tag" = BUSTER_PAIRED_RESOURCE
        test "$(hash < "$raw/manifest.bmf.json")" = "$manifest_digest"
        test "$(hash < "$raw/observations.txt")" = "$observations_digest"
        mkdir -p "$job_temp/paired-checker"
        cp "$raw/manifest.bmf.json" "$raw/observations.txt" "$job_temp/paired-checker/"
        cc -std=c17 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror \
            "$controller/tools/performance/paired.c" -lm -o "$report/paired"
        "$report/paired" report "$controller/tools/performance/plans/checker-sqlite.json" \
            "$job_temp/paired-checker/manifest.bmf.json" > "$report/paired.json"
        output paired true
    fi
    if [ -n "${PROGRAM_QUALITY_BASE:-}" ] &&
        attempt=$(jq -er '.blocks[] | select(.id=="programs" and .status=="complete") | .attempt' "$report/report.json") &&
        [[ "$attempt" =~ ^[0-9]+-[0-9]+$ ]] &&
        artifact=$(latest_artifact "$evidence" campaign-block-programs-); then
        raw="$artifact/raw/$attempt/program-quality"
        log="$report/state/blocks/programs/attempts/$attempt/c078.log"
        if [ -f "$raw/capture/manifest.bmf.json" ] && [ -f "$log" ] && [ "$(grep -c '^BUSTER_PROGRAM_QUALITY_RESOURCE ' "$log")" -eq 1 ]; then
            read -r tag manifest_digest < <(grep '^BUSTER_PROGRAM_QUALITY_RESOURCE ' "$log")
            if [ "$(hash < "$raw/capture/manifest.bmf.json")" = "$manifest_digest" ]; then
                output program_quality "$raw"
            fi
        elif [ ! -e "$raw/capture" ] && [ -f "$log" ] && [ "$(grep -c '^BUSTER_PROGRAM_QUALITY_INCOMPARABLE ' "$log")" -eq 1 ] &&
            jq -e '.status == "incomparable" and .exit_status == 0' "$raw/request.json" > /dev/null 2>&1; then
            # A pair of different build recipes (#4476): its request, without a capture, gives the report its reason.
            output program_quality "$raw"
        fi
    fi
    # The measures past their band (#4428), which the coverage record names: each complete block's cases' verified logs'
    # `BUSTER_MOVE CASE MEASURE VERDICT` lines, CASE the log's own, and the paired SQLite checker's regression. A move
    # that can't be read leaves the campaign incomplete: a state can't be passed by a measure no one could read.
    moves=()
    while IFS=$'\t' read -r block attempt; do
        for log in "$report/state/blocks/$block/attempts/$attempt"/c[0-9][0-9][0-9].log; do
            case_id=$(basename "$log" .log)
            while read -r tag id measure verdict extra; do
                if [ "$tag" = BUSTER_MOVE ] && [ "$id" = "$case_id" ] && [ -z "$extra" ] &&
                    [[ "$measure" =~ ^[a-z0-9-]+$ && "$verdict" =~ ^[a-z0-9.+%-]+$ ]]; then
                    moves+=("$id:$measure:$verdict")
                else
                    printf 'Block %s case %s has a move that is not CASE MEASURE VERDICT of its own case.\n' "$block" "$case_id" |
                        tee -a "$report/errors.txt" >&2
                    complete=false
                fi
            done < <(grep '^BUSTER_MOVE ' "$log" || true)
        done
    done < <(jq -r '.blocks[] | select(.status == "complete") | [.id, .attempt] | @tsv' "$report/report.json")
    if [ -f "$report/paired.json" ] && [ "$(jq -r .verdict "$report/paired.json")" = regression ]; then
        moves+=(c050:sqlite-checker:regression)
    fi
    joined=$(IFS=,; printf '%s' "${moves[*]}")
    if [ "${#joined}" -ge 512 ]; then
        printf 'The moves are longer than a coverage record holds: %s\n' "$joined" | tee -a "$report/errors.txt" >&2
        complete=false
        joined=
    fi
    output moves "$joined"
    test "$complete" = true
    ;;
*)
    echo "campaign: unknown transport command" >&2
    exit 2
    ;;
esac
