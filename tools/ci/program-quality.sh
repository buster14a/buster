#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Git/toolchain/artifact glue for #2039. The external C producer owns execution,
# semantic checks and deadlines; the first-party reader owns the verdict.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
cd -- "$root"
performance_commit=72f97e966723f5ef22318144344dee9619e603a3
performance_directory=docs/measurements/generated-programs-2039-2026-12-02
plan=tools/performance/plans/program-quality-v1.json
action=${1:-capture}

compile_capture()
{
    local evidence=$1 destination=$2
    if [ -n "${BUSTER_BUNDLE_RUNTIME_DIGEST:-}" ] && [ "$evidence" = "${BUSTER_BENCHMARK_BUILDS:?}/harness/program-quality" ]; then
        test "$(cat "$evidence/REVISION")" = "$performance_commit"
    else
        test "$(git -C "$evidence" rev-parse HEAD)" = "$performance_commit"
    fi
    timeout --kill-after=5s 30s "${CC:-clang}" -std=c17 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror \
        -I "$root/tools/performance" -I "$root/src/buster/compiler" \
        "$evidence/$performance_directory/capture.c" -lm -o "$destination"
}

case "$action" in
    fixtures)
        # The hosted workflow checks out this exact pin, separately from its
        # prepared offline corpus. No fetch or target-machine timing occurs.
        test "$#" -eq 2
        destination="${RUNNER_TEMP:?}/program-quality-capture-fixtures"
        compile_capture "$2" "$destination"
        "$destination" --self-test
        ;;
    check-helper)
        # Hosted functional control. Its observations are diagnostic only.
        test "$#" -eq 3
        evidence=$2
        compiler=$(realpath -- "$3")
        directory=$(mktemp -d "${RUNNER_TEMP:?}/program-quality-helper.XXXXXXXX")
        trap 'rm -rf -- "$directory"' EXIT
        destination="$directory/producer"
        compile_capture "$evidence" "$destination"
        revision=$(git rev-parse HEAD)
        identity=$(sha256sum < "$compiler" | cut -d' ' -f1)
        "$destination" --diagnostic --degrade-helper --profile targeted --plan "$plan" \
            --base "$compiler" --candidate "$compiler" --base-revision "$revision" --candidate-revision "$revision" \
            --clang "$(command -v clang)" --fixtures "$(realpath -- "$evidence/$performance_directory")" \
            --recipe "$identity" --host "$identity" --output "$directory/capture" --budget-ms 60000
        timeout --kill-after=5s 30s "${CC:-clang}" -std=c17 -D_GNU_SOURCE -O2 tools/performance/programs.c -lm -o "$directory/reader"
        "$directory/reader" report "$plan" "$directory/capture/manifest.bmf.json" > "$directory/verdict.json" || test -s "$directory/verdict.json"
        jq '{completed_cases,expected_cases,verdict,degradation_control,
            helper_case:(.cases[] | select(.id == "helpers") | {status,verdict,reason,recorded_complete_units,independent_units,quality})}' \
            "$directory/verdict.json"
        jq -e '.qualified == false and .degradation_control == "forced atomic-access helper detected" and
            any(.cases[]; .id == "helpers" and .status == "complete" and .verdict == "regression" and .independent_units == 4)' \
            "$directory/verdict.json" > /dev/null
        printf '%s\n' 'Hosted functional control: forced atomic-access helper reported as a quality regression.'
        ;;
    capture)
        test "$#" -le 1
        : "${RUNNER_TEMP:?}" "${PROGRAM_QUALITY_BASE:?}" "${GITHUB_SHA:?}" "${BUSTER_BENCHMARK_BUILDS:?}"
        unset CPATH C_INCLUDE_PATH
        profile=${PROGRAM_QUALITY_PROFILE:-targeted}
        case "$profile" in targeted|nightly) ;; *) echo 'program-quality: unknown profile' >&2; exit 2 ;; esac
        [[ "$PROGRAM_QUALITY_BASE" =~ ^[0-9a-f]{40}$ && "$GITHUB_SHA" =~ ^[0-9a-f]{40}$ ]]
        step_started=$SECONDS
        limit=${PROGRAM_QUALITY_REMAINING_MS:-180000}
        [[ "$limit" =~ ^[0-9]{1,7}$ ]]
        if [ -n "${BUSTER_CAMPAIGN_CASE:-}" ]; then
            begin="${BUSTER_CAMPAIGN_DIRECTORY:?}/state/blocks/$BUSTER_CAMPAIGN_BLOCK/attempts/$BUSTER_CAMPAIGN_ATTEMPT/begin.json"
            # /proc/uptime's first clock includes suspend, as does the block ledger.
            limit=$(jq -er --arg uptime "$(awk '{print $1}' /proc/uptime)" '
                .record | (.budget_ms - ((($uptime|tonumber) * 1000) - (.started_boottime_ns/1000000))) | floor
            ' "$begin")
        fi
        if [ "$limit" -gt 180000 ]; then limit=180000; fi
        capture_budget()
        {
            local remaining=$(( limit - (SECONDS - step_started) * 1000 - 15000 ))
            if [ "$remaining" -gt 120000 ]; then remaining=120000; fi
            printf '%s\n' "$remaining"
        }
        output="${PROGRAM_QUALITY_OUTPUT:-$RUNNER_TEMP/program-quality}"
        # Refuse stale evidence from a retry in the same directory.
        mkdir "$output"
        cp "$plan" "$output/program-quality-v1.json"
        jq -n --arg base "$PROGRAM_QUALITY_BASE" --arg candidate "$GITHUB_SHA" --arg profile "$profile" \
            --arg pin "$performance_commit" \
            '{portfolio:"generated-programs-v1",base:$base,candidate:$candidate,profile:$profile,harness_revision:$pin,capture_ceiling_ms:120000,status:"preparing"}' \
            > "$output/request.json"
        failure_reason='Compiler identity or preparation did not complete.'
        incomparable=false
        finish()
        {
            local result=$?
            trap - EXIT
            jq --argjson code "$result" --arg reason "$failure_reason" --argjson incomparable "$incomparable" \
                '.exit_status=$code |
                 .status=(if $incomparable then "incomparable" elif $code == 0 then "finished" else "incomplete" end) |
                 .reason=(if $incomparable or $code != 0 then $reason else "Capture finished; consult its declared case coverage." end)' \
                "$output/request.json" > "$output/request.tmp"
            mv "$output/request.tmp" "$output/request.json"
            exit "$result"
        }
        trap finish EXIT
        head_root=${PROGRAM_QUALITY_HEAD_ROOT:-$root}
        test "$(git -C "$head_root" rev-parse HEAD)" = "$GITHUB_SHA"
        test "$(git -C "$BUSTER_BENCHMARK_BUILDS/base" rev-parse HEAD)" = "$PROGRAM_QUALITY_BASE"
        base="$BUSTER_BENCHMARK_BUILDS/base/build/compiler"
        candidate="$head_root/build/compiler"
        test -x "$base" && test -x "$candidate"
        base_config=$(bash tools/ci/build-benchmarks.sh --source-root "$head_root" config-id "$PROGRAM_QUALITY_BASE")
        head_config=$(bash tools/ci/build-benchmarks.sh --source-root "$head_root" config-id "$GITHUB_SHA")
        jq --arg base "$base_config" --arg head "$head_config" \
            '.compiler_build_config={main:$base,head:$head}' "$output/request.json" > "$output/request.tmp"
        mv "$output/request.tmp" "$output/request.json"
        if [ "$base_config" != "$head_config" ]; then
            # Compilers built by different recipes are not this portfolio's comparison, and no capture says anything
            # about the pair. A nightly pair spans a day's merges or more (#4428), and most days change a recipe: the
            # pair is recorded as incomparable, with no capture and no verdict of either revision, and the block goes
            # on. A failed case would fail the snapshot, which would then never become the next pair's base (#4476).
            failure_reason='The compiler build recipes are incompatible.'
            incomparable=true
            printf 'BUSTER_PROGRAM_QUALITY_INCOMPARABLE %s %s\n' "$base_config" "$head_config"
            echo 'program-quality: incompatible compiler build recipes; the pair is recorded as incomparable' >&2
            exit 0
        fi
        recipe=$(printf '%s\n' "$base_config" "BUSTER_EXIT_HELPER=${BUSTER_EXIT_HELPER:-auto}" | sha256sum | cut -d' ' -f1)
        if [ "$(capture_budget)" -le 60000 ]; then
            failure_reason='Insufficient remaining job/step budget for preparation, capture and evidence retention.'
            echo 'program-quality: insufficient job/step time for preparation, capture and evidence retention' >&2
            exit 1
        fi
        evidence="$RUNNER_TEMP/program-quality-evidence"
        failure_reason='The reviewed capture harness could not be fetched within its preparation budget.'
        if [ -n "${BUSTER_BUNDLE_RUNTIME_DIGEST:-}" ]; then
            evidence="$BUSTER_BENCHMARK_BUILDS/harness/program-quality"
        else
            timeout --kill-after=5s 30s bash tools/ci/fetch-performance.sh "$performance_commit" "$performance_directory" "$evidence" \
                > "$output/preparation.log" 2>&1
        fi
        capture="$RUNNER_TEMP/program-quality-capture"
        failure_reason='The reviewed capture harness could not be built within its preparation budget.'
        compile_capture "$evidence" "$capture" >> "$output/preparation.log" 2>&1
        budget=$(capture_budget)
        failure_reason='No capture time remains before evidence retention.'
        test "$budget" -gt 0 || { echo 'program-quality: no capture time remains before evidence retention' >&2; exit 1; }
        jq --argjson budget "$budget" '.capture_budget_ms=$budget' "$output/request.json" > "$output/request.tmp"
        mv "$output/request.tmp" "$output/request.json"
        arguments=(--plan "$root/$plan" --profile "$profile" --budget-ms "$budget" --base "$base" --candidate "$candidate"
            --base-revision "$PROGRAM_QUALITY_BASE" --candidate-revision "$GITHUB_SHA" --clang "$(command -v clang)"
            --fixtures "$evidence/$performance_directory" --recipe "$recipe" --host "${PROGRAM_QUALITY_HOST:?}"
            --output "$output/capture")
        if [ "$profile" = nightly ]; then
            # Existing nightly measurements prepare and verify these exact
            # inputs first. Missing preparation remains explicit in the C
            # producer's coverage; it cannot turn into a smaller portfolio.
            arguments+=(--sqlite "${BUSTER_CORPUS:?}/sqlite" --speedtest "$RUNNER_TEMP/tier1-programs"
                --lua "$RUNNER_TEMP/tier1-programs/lua-5.4.8/src"
                --scripts "$root/build/tier1-programs-evidence/docs/measurements/tier1-reciprocal-141-2026-11-01/9700x/lua")
        fi
        # The existing host lock covers the step. The producer's deadline is
        # within the unchanged job deadline; repeated rounds add no layouts.
        cpu=$(awk '/^Cpus_allowed_list:/ { split($2, cpus, /[,-]/); print cpus[1] }' /proc/self/status)
        failure_reason='The bounded capture did not complete; consult its retained log and sealed case coverage.'
        taskset -c "$cpu" "$capture" "${arguments[@]}" > "$output/capture.log" 2>&1
        printf 'BUSTER_PROGRAM_QUALITY_RESOURCE %s\n' "$(sha256sum < "$output/capture/manifest.bmf.json" | cut -d' ' -f1)"
        ;;
    report)
        test "$#" -eq 1
        : "${RUNNER_TEMP:?}" "${GITHUB_SHA:?}"
        profile=${PROGRAM_QUALITY_PROFILE:-targeted}
        case "$profile" in targeted|nightly) ;; *) echo 'program-quality: unknown profile' >&2; exit 2 ;; esac
        output=${PROGRAM_QUALITY_INPUT-$RUNNER_TEMP/program-quality}
        report="$RUNNER_TEMP/program-quality-verdict.json"
        : > "$report"
        result=0
        if [ -n "$output" ] && [ -f "$output/capture/manifest.bmf.json" ] && \
            jq -e --arg base "${PROGRAM_QUALITY_BASE:-}" --arg head "$GITHUB_SHA" --arg profile "$profile" \
                '.base == $base and .candidate == $head and .profile == $profile' "$output/request.json" > /dev/null; then
            if timeout --kill-after=5s 45s cc -std=c17 -D_GNU_SOURCE -O2 tools/performance/programs.c -lm -o "$RUNNER_TEMP/programs"; then
                timeout --kill-after=5s 45s "$RUNNER_TEMP/programs" report "$plan" "$output/capture/manifest.bmf.json" > "$report" || result=$?
            else
                result=$?
            fi
            # The immutable request receipt is not evidence that the captured
            # portfolio actually used that request. Check the reader's verified
            # identities too, preserving the unrelated report as unqualified.
            if ! jq -e --arg base "${PROGRAM_QUALITY_BASE:-}" --arg head "$GITHUB_SHA" --arg profile "$profile" \
                '.base == $base and .candidate == $head and .profile == $profile' "$report" > /dev/null; then
                result=1
                if jq --arg base "${PROGRAM_QUALITY_BASE:-}" --arg head "$GITHUB_SHA" --arg profile "$profile" \
                    '.reported_verdict=.verdict | .reported_reason=.reason | .reported_completed_cases=.completed_cases |
                     .verdict="invalid_incomplete" | .qualified=false | .promotable=false | .completed_cases=0 |
                     .reason="Verified capture identities do not match the immutable request." |
                     .expected_identity={base:$base,candidate:$head,profile:$profile} |
                     .cases |= map(.reported_verdict=.verdict | .reported_status=.status | .reported_independent_units=.independent_units |
                       .verdict="invalid_incomplete" | .status="invalid_incomplete" | .independent_units=0)' \
                    "$report" > "$report.tmp"; then
                    mv "$report.tmp" "$report"
                else
                    : > "$report"
                fi
            fi
        fi
        if [ ! -s "$report" ]; then
            verdict=not_measured
            reason='This run did not request or admit this portfolio.'
            if [ "${PROGRAM_QUALITY_REQUESTED:-false}" = true ] && [ "${PROGRAM_QUALITY_ADMITTED:-false}" = true ]; then
                verdict=invalid_incomplete
                reason='The requested capture did not complete or no matching artifact was retained.'
                if [ -n "$output" ] && [ -f "$output/request.json" ] && jq -e --arg base "${PROGRAM_QUALITY_BASE:-}" --arg head "$GITHUB_SHA" --arg profile "$profile" \
                    '.base == $base and .candidate == $head and .profile == $profile and (.reason|type) == "string"' \
                    "$output/request.json" > /dev/null; then
                    reason=$(jq -r '.reason' "$output/request.json")
                fi
                result=1
            fi
            jq -n --slurpfile plan "$plan" --arg base "${PROGRAM_QUALITY_BASE:-}" --arg head "$GITHUB_SHA" \
                --arg profile "$profile" --arg verdict "$verdict" --arg reason "$reason" \
                '{portfolio:$plan[0].portfolio,profile:$profile,base:$base,candidate:$head,verdict:$verdict,reason:$reason,qualified:false,promotable:false,
                  completed_cases:0,expected_cases:($plan[0].profiles[$profile].cases|length),synthetic_degradation:false,
                  cases:[$plan[0].cases[] | . as $case | ($plan[0].profiles[$profile].cases | index($case.id)) as $selected |
                    {id:$case.id,status:(if $selected == null then "not_selected" elif $verdict == "not_measured" then "not_measured" else "incomplete" end),
                     verdict:(if $selected == null then "not_measured" else $verdict end),reason:$reason,independent_units:0,
                     planned_units:(if $selected == null then 0 else ($case.layouts|length) end)}]}' > "$report"
        fi
        if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
            jq -r '"### Generated-program quality\n\n`" + .portfolio + "`, profile `" + .profile + "`: **" + .verdict +
                "**; " + (.completed_cases|tostring) + "/" + (.expected_cases|tostring) + " selected cases complete.\n\n" +
                "| Case | Coverage | Verdict | Independent layouts |\n| --- | --- | --- | --- |\n" +
                ([.cases[] | "| " + .id + " | " + .status + " | " + .verdict + " | " +
                  (.independent_units|tostring) + "/" + (.planned_units|tostring) + " |"] | join("\n")) +
                "\n\nThe retained JSON separates compile latency, generated-program runtime, code size and quality. A single layout cannot establish a layout-robust runtime result."' \
                "$report" >> "$GITHUB_STEP_SUMMARY"
        fi
        exit "$result"
        ;;
    *) echo 'usage: program-quality.sh capture | report | fixtures PINNED_CHECKOUT | check-helper PINNED_CHECKOUT COMPILER' >&2; exit 2 ;;
esac
