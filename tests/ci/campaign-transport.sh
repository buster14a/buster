#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Real disposable Git trees and real sealed C receipts; no network or hardware.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
temporary=$(mktemp -d)
trap 'rm -rf -- "$temporary"' EXIT
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
mkdir -p "$temporary/repo/tools/ci" "$temporary/repo/src" "$temporary/runner" "$temporary/artifacts/campaign-prepare-1"
repo="$temporary/repo"
cp "$root/tools/ci/campaign.sh" "$root/tools/ci/build-benchmarks.sh" "$repo/tools/ci/"
printf 'int fixture;\n' > "$repo/fixture.c"
printf 'int source_fixture;\n' > "$repo/src/fixture.c"
git -C "$repo" -c init.templateDir= init -q
git -C "$repo" add .
git -C "$repo" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm fixture
export GITHUB_SHA=$(git -C "$repo" rev-parse HEAD)
export GITHUB_REPOSITORY=buster14a/buster
export GITHUB_RUN_ID=701 GITHUB_RUN_ATTEMPT=1
export RUNNER_TEMP="$temporary/runner"
export GITHUB_ENV="$temporary/environment" GITHUB_OUTPUT="$temporary/output"
export BUSTER_CI_CACHE="$temporary/cache"
export BUSTER_CAMPAIGN_REQUEST=fixture-request BUSTER_CAMPAIGN_PURPOSE=full
export BUSTER_CAMPAIGN_NATIVE_MODE=full
export BUSTER_CAMPAIGN_SELECTOR='{"checker":"true","measure":"all"}'
export MEASURE=all
: > "$GITHUB_ENV"
: > "$GITHUB_OUTPUT"
bash "$repo/tools/ci/campaign.sh" prepare-tree
directory=$(sed -n 's/^directory=//p' "$GITHUB_OUTPUT")
test "$(git -C "$directory/tree" rev-parse HEAD)" = "$GITHUB_SHA"
grep -qx 'prepare=true' "$GITHUB_OUTPUT"
test -f "$directory/tree/fixture.c"
# An unfinished preparation is retained and restarted cleanly, never reused.
printf 'unfinished\n' > "$directory/tree/incomplete"
# Crash after prepared.json and state publication, before the final marker.
printf '{}\n' > "$directory/prepared.json"
printf '{}\n' > "$directory/contract.json"
mkdir "$directory/state"
: > "$GITHUB_OUTPUT"
bash "$repo/tools/ci/campaign.sh" prepare-tree
test ! -e "$directory/tree/incomplete"
test -n "$(find "$directory/preparations" -name incomplete -type f -print -quit)"
test ! -e "$directory/prepared.json"
test ! -e "$directory/state"
test -n "$(find "$directory/preparations" -name prepared.json -type f -print -quit)"
# Immutable source/recipe/selector scope cannot be changed under a request ID.
if MEASURE=,lexer, bash "$repo/tools/ci/campaign.sh" prepare-tree > /dev/null 2>&1; then
    echo 'campaign transport accepted a changed selector' >&2
    exit 1
fi
if BUSTER_CAMPAIGN_NATIVE_MODE=smoke bash "$repo/tools/ci/campaign.sh" prepare-tree > /dev/null 2>&1; then
    echo 'campaign transport accepted a different native qualification mode' >&2
    exit 1
fi
jq -e '.native_mode=="full"' "$directory/specification.json" > /dev/null

tool="$temporary/campaign"
cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing -pthread "$root/tools/ci/campaign.c" -lm -o "$tool"
hash() { sha256sum | cut -d' ' -f1; }

# A small, valid prepared snapshot exercises the real prepare-tree reuse path
# without invoking save's native corpus/build prerequisites. Its explicit
# source inventory is fixture data, independently specifying every entry.
tree="$directory/tree"
for checkout in c-testsuite sqlite raddebugger; do
    mkdir -p "$tree/build/$checkout"
    git -C "$tree/build/$checkout" -c init.templateDir= init -q
done
printf 'int main(void) { return 0; }\n' > "$tree/build/c-testsuite/case.c"
printf 'int sqlite_fixture;\n' > "$tree/build/sqlite/sqlite3.c"
printf 'int raddebugger_fixture;\n' > "$tree/build/raddebugger/raddebugger.c"
for checkout in c-testsuite sqlite raddebugger; do
    git -C "$tree/build/$checkout" add .
    git -C "$tree/build/$checkout" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm fixture
done
(
    cd "$tree"
    sha256sum fixture.c src/fixture.c tools/ci/campaign.sh tools/ci/build-benchmarks.sh \
        build/c-testsuite/case.c build/sqlite/sqlite3.c build/raddebugger/raddebugger.c
) > "$directory/source.sha256"
printf '%s\t%s\t\0' \
    d src f src/fixture.c \
    d tools d tools/ci f tools/ci/campaign.sh f tools/ci/build-benchmarks.sh \
    d build/c-testsuite f build/c-testsuite/case.c \
    d build/sqlite f build/sqlite/sqlite3.c \
    d build/raddebugger f build/raddebugger/raddebugger.c | LC_ALL=C sort -z > "$directory/source.entries"
cp "$tool" "$directory/campaign"
jq -S -n '{host:"fixture",native:"passed",environment:{BUSTER_CAMPAIGN_NATIVE_MODE:"full"}}' > "$directory/environment.json"
: > "$directory/fixture-inputs.jsonl"
for path in "$directory/environment.json" "$directory/source.sha256" "$directory/source.entries" \
    "$directory/specification.json" "$directory/campaign"; do
    digest=$(hash < "$path")
    jq -cn --arg path "$path" --arg digest "$digest" '{path:$path,sha256:$digest}' >> "$directory/fixture-inputs.jsonl"
done
jq -s . "$directory/fixture-inputs.jsonl" > "$directory/fixture-inputs.json"
identity=$(printf fixture | hash)
jq -S --arg corpus "$identity" --slurpfile inputs "$directory/fixture-inputs.json" \
    '{version:1,request,source,base,harness:.recipe,corpus:$corpus,config,campaign_seconds:60,
      inputs:$inputs[0],blocks:[{id:"machine",seconds:30,cases:["c001"]}]}' \
    "$directory/specification.json" > "$directory/contract.json"
campaign=$(hash < "$directory/contract.json")
jq -S --arg campaign "$campaign" --arg tree "$tree" \
    '.+{version:1,campaign:$campaign,tree:$tree,preparation_seconds:0}' \
    "$directory/environment.json" > "$directory/prepared.json"
(
    cd "$directory"
    sha256sum contract.json prepared.json source.sha256 source.entries specification.json environment.json
) > "$directory/prepared.sha256"
hash < "$directory/prepared.sha256" > "$directory/prepared.complete"
: > "$GITHUB_OUTPUT"
bash "$repo/tools/ci/campaign.sh" prepare-tree
grep -qx 'prepare=false' "$GITHUB_OUTPUT"
grep -qx 'BUSTER_CAMPAIGN_NATIVE_MODE=full' "$GITHUB_ENV"
: > "$GITHUB_OUTPUT"
BUSTER_CAMPAIGN_DIRECTORY="$directory" BUSTER_CAMPAIGN_HOST=fixture bash "$repo/tools/ci/campaign.sh" save
sed -n 's/^matrix=//p' "$GITHUB_OUTPUT" | jq -e \
    '.include == [{"block":"machine","seconds":30,"minutes":13}]' > /dev/null

reject_prepared()
{
    local reason=$1
    if bash "$repo/tools/ci/campaign.sh" prepare-tree > "$temporary/prepared-rejection.log" 2>&1; then
        printf 'campaign transport reused %s\n' "$reason" >&2
        exit 1
    fi
}
printf 'int added_source;\n' > "$tree/src/added.c"
reject_prepared 'an added source file'
rm "$tree/src/added.c"
cp "$tree/src/fixture.c" "$temporary/original-source.c"
printf 'int changed_source;\n' >> "$tree/src/fixture.c"
reject_prepared 'modified tracked source'
cp "$temporary/original-source.c" "$tree/src/fixture.c"
printf 'int extra_case;\n' > "$tree/build/c-testsuite/extra.c"
reject_prepared 'an extra c-testsuite input'
rm "$tree/build/c-testsuite/extra.c"
cp "$tree/build/c-testsuite/case.c" "$temporary/original-case.c"
rm "$tree/build/c-testsuite/case.c"
ln -s "$temporary/original-case.c" "$tree/build/c-testsuite/case.c"
# Its bytes still match source.sha256: the inventory must reject the changed kind.
reject_prepared 'a c-testsuite file replaced with a symlink'
rm "$tree/build/c-testsuite/case.c"
cp "$temporary/original-case.c" "$tree/build/c-testsuite/case.c"
cp "$tree/build/raddebugger/raddebugger.c" "$temporary/original-raddebugger.c"
printf 'int changed_raddebugger;\n' >> "$tree/build/raddebugger/raddebugger.c"
reject_prepared 'modified RAD Debugger source'
cp "$temporary/original-raddebugger.c" "$tree/build/raddebugger/raddebugger.c"
printf 'int added_raddebugger;\n' > "$tree/build/raddebugger/added.c"
reject_prepared 'an extra RAD Debugger input'
rm "$tree/build/raddebugger/added.c"
rm "$tree/build/raddebugger/raddebugger.c"
ln -s "$temporary/original-raddebugger.c" "$tree/build/raddebugger/raddebugger.c"
reject_prepared 'RAD Debugger source replaced with a symlink'
rm "$tree/build/raddebugger/raddebugger.c"
cp "$temporary/original-raddebugger.c" "$tree/build/raddebugger/raddebugger.c"
: > "$GITHUB_OUTPUT"
bash "$repo/tools/ci/campaign.sh" prepare-tree
grep -qx 'prepare=false' "$GITHUB_OUTPUT"

# Accepted evidence makes a missing final preparation marker damage. Reuse
# must refuse it without clearing or archiving the already measured state.
"$tool" init "$directory/contract.json" "$directory/state" > /dev/null
"$tool" begin "$directory/contract.json" "$directory/state" machine accepted-1 > /dev/null
"$tool" step "$directory/contract.json" "$directory/state" machine accepted-1 c001 -- /bin/true
printf '{"c001":{"outcome":"success","conclusion":"success"}}\n' > "$temporary/prepared-outcomes.json"
"$tool" finish "$directory/contract.json" "$directory/state" machine accepted-1 "$temporary/prepared-outcomes.json" > /dev/null
cp "$directory/state/blocks/machine/complete.json" "$temporary/accepted-complete.json"
mv "$directory/prepared.complete" "$temporary/prepared.complete"
reject_prepared 'missing preparation marker after accepted evidence'
cmp "$temporary/accepted-complete.json" "$directory/state/blocks/machine/complete.json"
test -f "$tree/src/fixture.c"
mv "$temporary/prepared.complete" "$directory/prepared.complete"

export BUSTER_CAMPAIGN_REQUEST=''
export BUSTER_CAMPAIGN_PURPOSE=backlog BUSTER_CAMPAIGN_SNAPSHOT=$GITHUB_SHA
export BUSTER_NIGHTLY_REQUEST=20261130.101.1.admit
: > "$GITHUB_OUTPUT"
bash "$repo/tools/ci/campaign.sh" prepare-tree
nightly=$(sed -n 's/^directory=//p' "$GITHUB_OUTPUT")
export BUSTER_NIGHTLY_REQUEST=20261130.102.2.admit GITHUB_RUN_ID=702
: > "$GITHUB_OUTPUT"
bash "$repo/tools/ci/campaign.sh" prepare-tree
test "$nightly" = "$(sed -n 's/^directory=//p' "$GITHUB_OUTPUT")"
export BUSTER_NIGHTLY_REQUEST=20261201.103.1.admit
: > "$GITHUB_OUTPUT"
bash "$repo/tools/ci/campaign.sh" prepare-tree
test "$nightly" != "$(sed -n 's/^directory=//p' "$GITHUB_OUTPUT")"

# An explicit request ID must not turn a previous calendar cycle's samples
# into fresh nightly evidence, even when the source and snapshot pin repeat.
for purpose in backlog snapshot; do
    export BUSTER_CAMPAIGN_PURPOSE=$purpose BUSTER_CAMPAIGN_REQUEST="explicit-nightly-$purpose"
    export BUSTER_NIGHTLY_REQUEST=20261130.201.1.admit
    : > "$GITHUB_OUTPUT"
    bash "$repo/tools/ci/campaign.sh" prepare-tree
    explicit=$(sed -n 's/^directory=//p' "$GITHUB_OUTPUT")
    jq -e '.cycle=="20261130"' "$explicit/specification.json" > /dev/null
    export BUSTER_NIGHTLY_REQUEST=20261130.202.2.admit
    : > "$GITHUB_OUTPUT"
    bash "$repo/tools/ci/campaign.sh" prepare-tree
    test "$explicit" = "$(sed -n 's/^directory=//p' "$GITHUB_OUTPUT")"
    if BUSTER_NIGHTLY_REQUEST=20261201.203.1.admit bash "$repo/tools/ci/campaign.sh" prepare-tree > /dev/null 2>&1; then
        echo "campaign transport reused explicit $purpose evidence across calendar cycles" >&2
        exit 1
    fi
    jq -e '.cycle=="20261130"' "$explicit/specification.json" > /dev/null
done

identity=$(printf fixture | hash)
jq -S -n '{host:"fixture",native:"passed",environment:{BUSTER_CAMPAIGN_NATIVE_MODE:"full"}}' > "$temporary/environment.json"
digest=$(hash < "$temporary/environment.json")
jq -S -n --arg hash "$identity" --arg source "$GITHUB_SHA" --arg path "$temporary/environment.json" --arg digest "$digest" \
    '{version:1,request:$hash,source:$source,base:"",harness:$hash,corpus:$hash,config:$hash,campaign_seconds:60,
      inputs:[{path:$path,sha256:$digest}],blocks:[{id:"machine",seconds:20,cases:["c001"]},{id:"frontend",seconds:20,cases:["c002"]}]}' \
    > "$temporary/contract.json"
campaign=$(hash < "$temporary/contract.json")
jq -S --arg campaign "$campaign" --arg tree "$repo" '.+{version:1,campaign:$campaign,tree:$tree,preparation_seconds:0}' \
    "$temporary/environment.json" > "$temporary/prepared.json"
cp "$temporary/contract.json" "$temporary/prepared.json" "$temporary/environment.json" "$temporary/artifacts/campaign-prepare-1/"
"$tool" init "$temporary/contract.json" "$temporary/state"
for pair in machine:c001 frontend:c002; do
    block=${pair%:*}
    case_id=${pair#*:}
    "$tool" begin "$temporary/contract.json" "$temporary/state" "$block" test-1
    if [ "$block" = machine ]; then
        export BUSTER_CAMPAIGN_TREE="$repo" BUSTER_CAMPAIGN_DIRECTORY="$temporary"
        export BUSTER_CAMPAIGN_TOOL="$tool" BUSTER_CAMPAIGN_BLOCK=$block BUSTER_CAMPAIGN_ATTEMPT=test-1
        export BUSTER_CAMPAIGN_CASE=$case_id BUSTER_CAMPAIGN_TEMP="$temporary/step-temp"
        mkdir "$BUSTER_CAMPAIGN_TEMP"
        cat > "$temporary/generated-script" <<'SCRIPT'
test "$PWD" = "$BUSTER_CAMPAIGN_TREE"
test "$RUNNER_TEMP" = "$BUSTER_CAMPAIGN_TEMP"
test "$BUSTER_EXIT_HELPER" = 0
printf 'complete script body\n'
printf 'BUSTER_MOVE c001 fixture +0.700%%\n'
SCRIPT
        BUSTER_EXIT_HELPER=1 bash "$root/tools/ci/campaign-step.sh" "$temporary/generated-script"
        cmp "$temporary/generated-script" "$BUSTER_CAMPAIGN_TEMP/c001.command.sh"
        grep -q '^BUSTER_CAMPAIGN_SCRIPT [0-9a-f]\{64\}$' "$temporary/state/blocks/machine/attempts/test-1/c001.log"
        grep -qx 'complete script body' "$temporary/state/blocks/machine/attempts/test-1/c001.log"
    else
        "$tool" step "$temporary/contract.json" "$temporary/state" "$block" test-1 "$case_id" -- /bin/true
    fi
    jq -n --arg case "$case_id" '{($case):{outcome:"success",conclusion:"success"}}' > "$temporary/outcomes.json"
    "$tool" finish "$temporary/contract.json" "$temporary/state" "$block" test-1 "$temporary/outcomes.json"
    artifact="$temporary/artifacts/campaign-block-$block-1"
    mkdir -p "$artifact/state/blocks"
    cp "$temporary/contract.json" "$temporary/prepared.json" "$artifact/"
    cp -a "$temporary/state/blocks/$block" "$artifact/state/blocks/"
    printf '{"window":"open"}\n' > "$artifact/job.json"
done

export BUSTER_CAMPAIGN_ID=$campaign
export BUSTER_CAMPAIGN_PREPARE_RESULT=success BUSTER_CAMPAIGN_BLOCKS_RESULT=success
run_collect()
{
    local name=$1
    export RUNNER_TEMP="$temporary/$name"
    mkdir "$RUNNER_TEMP"
    : > "$GITHUB_OUTPUT"
    bash "$root/tools/ci/campaign.sh" collect "$temporary/artifacts"
}
run_collect complete > "$temporary/complete.log"
jq -e '.complete and .completed_blocks==2 and .required_blocks==2' "$RUNNER_TEMP/campaign-report/report.json" > /dev/null
grep -qx paired=false "$GITHUB_OUTPUT"
# A case's move past its band is the record's (#4428).
grep -qx 'moves=c001:fixture:+0.700%' "$GITHUB_OUTPUT"

mv "$temporary/artifacts/campaign-prepare-1" "$temporary/missing-preparation"
if BUSTER_CAMPAIGN_PREPARE_RESULT=failure run_collect missing-preparation-result > "$temporary/missing-preparation.log"; then
    echo 'missing preparation passed' >&2
    exit 1
fi
jq -e '.status=="incomplete" and (.complete|not) and .completed_blocks==0 and .preparation_result=="failure" and
    .reason=="missing or ambiguous preparation artifact"' "$temporary/missing-preparation-result/campaign-report/report.json" > /dev/null
grep -qx paired=false "$GITHUB_OUTPUT"
mv "$temporary/missing-preparation" "$temporary/artifacts/campaign-prepare-1"

mv "$temporary/artifacts/campaign-prepare-1/contract.json" "$temporary/partial-preparation-contract"
if run_collect partial-preparation > "$temporary/partial-preparation.log" 2>&1; then
    echo 'partial preparation passed' >&2
    exit 1
fi
jq -e '.status=="incomplete" and (.complete|not) and .completed_blocks==0 and
    .reason=="unverifiable preparation artifact"' "$temporary/partial-preparation/campaign-report/report.json" > /dev/null
grep -qx paired=false "$GITHUB_OUTPUT"
mv "$temporary/partial-preparation-contract" "$temporary/artifacts/campaign-prepare-1/contract.json"

# Re-run failed jobs keeps the preparation and successful block artifact from
# attempt 1, but publishes the retried block at attempt 2.
cp -a "$temporary/artifacts/campaign-block-frontend-1" "$temporary/artifacts/campaign-block-frontend-2"
export GITHUB_RUN_ATTEMPT=2
run_collect failed-job-rerun > "$temporary/failed-job-rerun.log"
jq -e '.complete and .completed_blocks==2' "$RUNNER_TEMP/campaign-report/report.json" > /dev/null
rm -rf "$temporary/artifacts/campaign-block-frontend-2"

mv "$temporary/artifacts/campaign-block-frontend-1" "$temporary/missing-block"
if run_collect missing > "$temporary/missing.log" 2>&1; then echo 'missing block passed' >&2; exit 1; fi
jq -e '(.complete|not) and .completed_blocks==1' "$RUNNER_TEMP/campaign-report/report.json" > /dev/null
mv "$temporary/missing-block" "$temporary/artifacts/campaign-block-frontend-1"

cp -a "$temporary/artifacts/campaign-block-frontend-1" "$temporary/artifacts/campaign-block-frontend-duplicate"
if run_collect duplicate > "$temporary/duplicate.log" 2>&1; then echo 'duplicate block passed' >&2; exit 1; fi
rm -rf "$temporary/artifacts/campaign-block-frontend-duplicate"

printf 'tampered\n' >> "$temporary/artifacts/campaign-block-frontend-1/state/blocks/frontend/attempts/test-1/c002.log"
if run_collect tampered > "$temporary/tampered.log" 2>&1; then echo 'tampered raw log passed' >&2; exit 1; fi
cp "$temporary/state/blocks/frontend/attempts/test-1/c002.log" \
    "$temporary/artifacts/campaign-block-frontend-1/state/blocks/frontend/attempts/test-1/c002.log"

export BUSTER_CAMPAIGN_BLOCKS_RESULT=failure
printf '{"window":"closed"}\n' > "$temporary/artifacts/campaign-block-frontend-1/job.json"
if run_collect closed > "$temporary/closed.log" 2>&1; then echo 'closed window passed' >&2; exit 1; fi
grep -qx window=closed "$GITHUB_OUTPUT"
export BUSTER_CAMPAIGN_BLOCKS_RESULT=success

other=$(printf other-contract | hash)
export BUSTER_CAMPAIGN_ID=$other
if run_collect identity > "$temporary/identity.log" 2>&1; then echo 'wrong requested campaign passed' >&2; exit 1; fi
printf '%s\n' 'Campaign transport: native mode, source closure, preparation restart/reuse, protected accepted evidence, calendar identity, moves and complete/partial/tampered artifact fixtures passed.'
