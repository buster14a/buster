#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Exercise capture admission, the nightly handoff and hosted reporting with
# stand-in tools. No compiler build, network or native timing is used.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
cd -- "$root"
temporary=$(mktemp -d)
trap 'rm -rf -- "$temporary"' EXIT
mkdir "$temporary/bin"
cat > "$temporary/bin/cc" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
destination=''
while [ "$#" -gt 0 ]; do
    if [ "$1" = -o ]; then destination=$2; shift; fi
    shift
done
test -n "$destination"
cp "$PROGRAM_QUALITY_FIXTURE_READER" "$destination"
chmod +x "$destination"
SH
cat > "$temporary/reader" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
cat "$PROGRAM_QUALITY_FIXTURE_JSON"
SH
chmod +x "$temporary/bin/cc" "$temporary/reader"
export PATH="$temporary/bin:$PATH" PROGRAM_QUALITY_FIXTURE_READER="$temporary/reader"
export GITHUB_SHA=1111111111111111111111111111111111111111
export PROGRAM_QUALITY_BASE=2222222222222222222222222222222222222222
export PROGRAM_QUALITY_PROFILE=targeted
plan=tools/performance/plans/program-quality-v1.json
sequence=0

# Exercise the exact nightly recipe against the capture wrapper's SHA-256
# contract, without acquiring the native host or preparing any compilers.
awk '
    /^        id: c078$/ { step = 1 }
    step && /^        run:/ {
        if ($0 == "        run: |") { body = 1; next }
        sub(/^        run: /, ""); print; exit
    }
    body && /^          / { print substr($0, 11); next }
    body { exit }
' .github/workflows/9700x.yml > "$temporary/nightly-step"
test -s "$temporary/nightly-step"
mkdir -p "$temporary/nightly/tools/ci"
cat > "$temporary/nightly/tools/ci/program-quality.sh" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
[[ "$#" -eq 1 && "$1" = capture ]]
printf '%s\n' "${PROGRAM_QUALITY_HOST:?}"
SH
(
    cd "$temporary/nightly"
    label=9700X/fixture/gcc-16/glibc-2.43/sw-0123456789abcdef
    expected=$(printf '%s\n' "$label" | sha256sum | cut -d' ' -f1)
    actual=$(PROGRAM_QUALITY_HOST_LABEL="$label" bash -eo pipefail "$temporary/nightly-step")
    test "$actual" = "$expected"
    if PROGRAM_QUALITY_HOST_LABEL= bash -eo pipefail "$temporary/nightly-step" > /dev/null 2>&1; then
        echo 'nightly capture accepted an empty host identity' >&2
        exit 1
    fi
)

new_case()
{
    sequence=$((sequence + 1))
    export RUNNER_TEMP="$temporary/case-$sequence"
    mkdir "$RUNNER_TEMP"
    export GITHUB_STEP_SUMMARY="$RUNNER_TEMP/summary.md"
}

# Capture must read the block budget from the sealed record before checking
# compiler identity. Missing compiler fixtures then leave a retained refusal.
new_case
campaign="$temporary/campaign"
attempt="$campaign/state/blocks/programs/attempts/capture-1"
mkdir -p "$attempt"
jq -n --arg uptime "$(awk '{print $1}' /proc/uptime)" \
    '{record:{budget_ms:120000,started_boottime_ns:(($uptime|tonumber)*1000000000)},sha256:"fixture"}' \
    > "$attempt/begin.json"
if BUSTER_CAMPAIGN_CASE=c078 BUSTER_CAMPAIGN_DIRECTORY="$campaign" BUSTER_CAMPAIGN_BLOCK=programs \
    BUSTER_CAMPAIGN_ATTEMPT=capture-1 BUSTER_BENCHMARK_BUILDS="$temporary/missing-builds" \
    bash tools/ci/program-quality.sh capture > "$RUNNER_TEMP/capture.log" 2>&1; then
    echo 'program-quality: capture accepted missing compiler fixtures' >&2
    exit 1
fi
jq -e '.status == "incomplete" and .reason == "Compiler identity or preparation did not complete."' \
    "$RUNNER_TEMP/program-quality/request.json" > /dev/null

for selection in false:false true:false true:true; do
    new_case
    IFS=: read -r PROGRAM_QUALITY_REQUESTED PROGRAM_QUALITY_ADMITTED <<< "$selection"
    export PROGRAM_QUALITY_REQUESTED PROGRAM_QUALITY_ADMITTED
    status=0
    bash tools/ci/program-quality.sh report || status=$?
    expected=not_measured
    if [ "$selection" = true:true ]; then expected=invalid_incomplete; test "$status" -eq 1; else test "$status" -eq 0; fi
    jq -e --arg expected "$expected" \
        '.verdict == $expected and .completed_cases == 0 and .expected_cases == 5 and (.cases|length) == 7 and
         ([.cases[]|select(.status == "not_selected")]|length) == 2' \
        "$RUNNER_TEMP/program-quality-verdict.json" > /dev/null
done

export PROGRAM_QUALITY_REQUESTED=true PROGRAM_QUALITY_ADMITTED=true
for changed in none base candidate profile; do
    new_case
    mkdir -p "$RUNNER_TEMP/program-quality/capture"
    printf '{}\n' > "$RUNNER_TEMP/program-quality/capture/manifest.bmf.json"
    jq -n --arg base "$PROGRAM_QUALITY_BASE" --arg candidate "$GITHUB_SHA" --arg profile "$PROGRAM_QUALITY_PROFILE" \
        '{base:$base,candidate:$candidate,profile:$profile}' > "$RUNNER_TEMP/program-quality/request.json"
    export PROGRAM_QUALITY_FIXTURE_JSON="$RUNNER_TEMP/reader.json"
    jq -n --slurpfile plan "$plan" --arg base "$PROGRAM_QUALITY_BASE" --arg candidate "$GITHUB_SHA" --arg profile "$PROGRAM_QUALITY_PROFILE" \
        --arg changed "$changed" \
        '{portfolio:"generated-programs-v1",base:$base,candidate:$candidate,profile:$profile,verdict:"pass",qualified:true,promotable:false,completed_cases:5,expected_cases:5,
          cases:[$plan[0].cases[]|{id:.id,status:"complete",verdict:"pass",independent_units:4,planned_units:4}]} |
         if $changed == "none" then . elif $changed == "profile" then .profile="nightly"
         else .[$changed]="3333333333333333333333333333333333333333" end' > "$PROGRAM_QUALITY_FIXTURE_JSON"
    status=0
    bash tools/ci/program-quality.sh report || status=$?
    if [ "$changed" = none ]; then
        test "$status" -eq 0
        jq -e '.verdict == "pass"' "$RUNNER_TEMP/program-quality-verdict.json" > /dev/null
    else
        test "$status" -eq 1
        jq -e --arg base "$PROGRAM_QUALITY_BASE" --arg candidate "$GITHUB_SHA" \
            '.verdict == "invalid_incomplete" and .reported_verdict == "pass" and .qualified == false and .promotable == false and
             .completed_cases == 0 and .reported_completed_cases == 5 and
             .expected_identity.base == $base and .expected_identity.candidate == $candidate and .expected_identity.profile == "targeted" and
             all(.cases[]; .verdict == "invalid_incomplete" and .status == "invalid_incomplete" and .independent_units == 0 and .reported_independent_units == 4)' \
            "$RUNNER_TEMP/program-quality-verdict.json" > /dev/null
    fi
done
printf 'program-quality: nightly host identity, missing/deferred coverage and stale reports checked\n'
