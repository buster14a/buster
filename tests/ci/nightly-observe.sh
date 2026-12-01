#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Fixed API responses exercise bounded collection without network or hardware.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$root"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/fixtures" "$work/bin"
fixtures="$work/fixtures"
fail() { printf 'nightly-observe fixtures: %s\n' "$1" >&2; exit 1; }
expect() { grep -E -- "$2" "$1" > /dev/null || { cat "$1" >&2; fail "$3"; }; }
bash -n tools/ci/nightly-observe.sh
cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing tools/ci/nightly.c -o "$work/nightly"
if [[ "$#" -eq 0 ]]; then
    "$work/nightly" --self-test
    cc -std=c17 -O1 -g -Wall -Wextra -Werror -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize-recover=all tools/ci/nightly.c -o "$work/nightly-sanitize"
    ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 "$work/nightly-sanitize" --self-test
elif [[ "$#" -ne 1 || "$1" != --glue-only ]]; then
    fail 'usage: nightly-observe.sh [--glue-only]'
fi

sha=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
other=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
snapshot=$(date -u -d '2026-11-26 10:00:00' +%s)
pinned=$(date -u -d '2026-11-25 21:15:00' +%s)
printf '# buster-nightly-ledger 1\ncycle\t2026-11-26\t%s\t9000\t%s\n' "$sha" "$pinned" > "$fixtures/ledger.tsv"
(cd "$fixtures" && zip -q ledger.zip ledger.tsv)
printf '# buster-nightly-ledger 1\n' > "$fixtures/ledger.tsv"
(cd "$fixtures" && zip -q empty-ledger.zip ledger.tsv)
cat > "$fixtures/worker.c" <<'C'
#define BUSTER_NIGHTLY_WINDOW_START_HOUR 2
#define BUSTER_NIGHTLY_WINDOW_END_HOUR 8
C
jq -n --arg content "$(base64 -w0 "$fixtures/worker.c")" --arg sha "$(git hash-object "$fixtures/worker.c")" --argjson size "$(wc -c < "$fixtures/worker.c")" \
    '{type:"file",encoding:"base64",path:"tools/ci/nightly.c",content:$content,sha:$sha,size:$size}' > "$fixtures/worker.json"
jq -n --arg sha "$sha" '{id:700,run_attempt:1,event:"workflow_dispatch",status:"completed",conclusion:"success",head_sha:$sha,path:".github/workflows/9700x.yml",head_branch:("nightly/"+$sha),created_at:"2026-11-26T01:15:00Z",run_started_at:"2026-11-26T01:15:00Z",updated_at:"2026-11-26T01:55:00Z",head_repository:{id:1421805693},display_title:("Nightly snapshot (admit) of "+$sha+" [20261126.9000.1.admit]")}' > "$fixtures/run-1.json"
jq '.run_attempt=2 | .run_started_at="2026-11-26T02:00:00Z" | .updated_at="2026-11-26T02:30:00Z" | .conclusion="failure"' "$fixtures/run-1.json" > "$fixtures/run-2.json"
jq -n '{total_count:1,jobs:[{id:1001,run_id:700,run_attempt:1,status:"completed",conclusion:"success",name:"Native tests and benchmarks on Benchpress (Ryzen 7 9700X)",started_at:"2026-11-26T01:20:00Z",completed_at:"2026-11-26T01:50:00Z"}]}' > "$fixtures/jobs-1.json"
jq '.jobs[0].id=1002 | .jobs[0].run_attempt=2 | .jobs[0].conclusion="failure" | .jobs[0].started_at="2026-11-26T02:05:00Z" | .jobs[0].completed_at="2026-11-26T02:25:00Z"' "$fixtures/jobs-1.json" > "$fixtures/jobs-2.json"
cat > "$fixtures/record.tsv" <<EOF
format	buster-coverage-record-1
repository	1421805693
run	700
attempt	1
event	workflow_dispatch
purpose	snapshot
request	20261126.9000.1.admit
commit	$sha
tree	$other
parent	$other
parent_tree	$other
pr_head	-
snapshot	$sha
workflow	$other
selector	$other
inventory	$other
toolchain	$other
corpus	$other
mode	on
code	true
measure	-
gates	checker,zen5
changes_result	skipped
evidence_result	success
scope	plain
hosted	run
hosted_source	-
native_evidence	run
native_source	-
measurement_evidence	run
measurement_source	-
hardware	admit
hardware_reason	admitted
test_result	success
fuzz_result	skipped
benchmark_result	success
window	open
native	passed
host	9700X/6.17.1-arch1/0xb404023/gcc-15.2.1/glibc_2.42/sw-0123456789abcdef
qualification_result	success
override	-
coverage	full
outcome	complete
EOF
(cd "$fixtures" && zip -q record-1.zip record.tsv)
sed 's/buster-coverage-record-1/buster-coverage-record-2/' "$fixtures/record.tsv" > "$fixtures/campaign-record.tsv"
printf 'hardware_protocol\tcampaign\n' >> "$fixtures/campaign-record.tsv"
mkdir "$fixtures/campaign-record"
cp "$fixtures/campaign-record.tsv" "$fixtures/campaign-record/record.tsv"
(cd "$fixtures/campaign-record" && zip -q ../campaign-record.zip record.tsv)
# The native blocks finish by 08:00 Madrid. Their hosted aggregation and publication may use the reporting grace.
jq '.updated_at="2026-11-26T07:25:00Z"' "$fixtures/run-1.json" > "$fixtures/campaign-run.json"
jq '
    .jobs[0].started_at="2026-11-26T07:05:00Z" | .jobs[0].completed_at="2026-11-26T07:10:00Z" |
    .jobs += [{id:1100,run_id:700,run_attempt:1,status:"completed",conclusion:"success",
               name:"Prepare native campaign on Benchpress (Ryzen 7 9700X)",
               started_at:"2026-11-26T01:20:00Z",completed_at:"2026-11-26T01:30:00Z"}] |
    ["machine","object","frontend","paired","checker-compare","compiler","backend","programs","vectors","helpers"] as $blocks |
    .jobs += [range(0;10) as $i | {id:(1101+$i),run_id:700,run_attempt:1,status:"completed",conclusion:"success",
                  name:("Native measurement block ("+$blocks[$i]+")"),
                  started_at:(("2026-11-26T02:00:00Z"|fromdateiso8601)+($i*60)|todateiso8601),
                  completed_at:(("2026-11-26T02:01:00Z"|fromdateiso8601)+($i*60)|todateiso8601)}] |
    .jobs[-1].started_at="2026-11-26T06:54:00Z" | .jobs[-1].completed_at="2026-11-26T07:00:00Z" |
    .total_count=(.jobs|length)' "$fixtures/jobs-1.json" > "$fixtures/campaign-jobs.json"
# A failed-job rerun keeps the first attempt's preparation and nine successful blocks. Only helpers and the
# hosted aggregate rerun; the independently fetched old job list must not be confused with attempt two's list.
jq '.conclusion="failure" | .updated_at="2026-11-26T06:39:00Z"' "$fixtures/campaign-run.json" > "$fixtures/campaign-rerun-1.json"
jq '.run_attempt=2 | .run_started_at="2026-11-26T06:40:00Z"' "$fixtures/campaign-run.json" > "$fixtures/campaign-rerun-2.json"
jq '.jobs[0].conclusion="failure" | .jobs[0].started_at="2026-11-26T06:36:00Z" | .jobs[0].completed_at="2026-11-26T06:38:00Z" |
    .jobs[-1].conclusion="failure" | .jobs[-1].started_at="2026-11-26T06:30:00Z" | .jobs[-1].completed_at="2026-11-26T06:35:00Z"' \
    "$fixtures/campaign-jobs.json" > "$fixtures/campaign-rerun-jobs-1.json"
jq '.jobs=[.jobs[0],.jobs[-1]] | .jobs |= map(.id += 1000 | .run_attempt=2) | .total_count=(.jobs|length)' \
    "$fixtures/campaign-jobs.json" > "$fixtures/campaign-rerun-jobs-2.json"
sed -e $'s/^benchmark_result\tsuccess$/benchmark_result\tfailure/' -e $'s/^outcome\tcomplete$/outcome\tfailed/' \
    "$fixtures/campaign-record.tsv" > "$fixtures/campaign-record/record.tsv"
(cd "$fixtures/campaign-record" && zip -q ../campaign-rerun-record-1.zip record.tsv)
sed $'s/^attempt\t1$/attempt\t2/' "$fixtures/campaign-record.tsv" > "$fixtures/campaign-record/record.tsv"
(cd "$fixtures/campaign-record" && zip -q ../campaign-rerun-record-2.zip record.tsv)
sed -i -e $'s/^attempt\t1$/attempt\t2/' -e $'s/^benchmark_result\tsuccess$/benchmark_result\tfailure/' -e $'s/^native\tpassed$/native\tstarted/' -e $'s/^outcome\tcomplete$/outcome\tblocked-native/' "$fixtures/record.tsv"
(cd "$fixtures" && zip -q record-2.zip record.tsv)

cat > "$work/bin/gh" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
[[ "$#" -eq 4 && "$1 $2 $3" == 'api --method GET' ]] || { printf 'observer attempted a non-GET API operation\n' >&2; exit 99; }
endpoint=$4
printf '%s\n' "$endpoint" >> "$FIXTURES/calls.log"
case "$endpoint" in
    repos/buster14a/buster/actions/workflows/nightly-backfill.yml/runs*)
        # A failed coordinator is deliberate: ledger evidence does not need green.
        printf '{"workflow_runs":[{"id":9000,"head_repository":{"id":1421805693},"head_branch":"main","event":"schedule","path":".github/workflows/nightly-backfill.yml","status":"completed","conclusion":"failure"}]}' ;;
    repos/buster14a/buster/actions/runs/9000/artifacts*)
        published='2026-11-26T08:45:00Z'
        [[ "$CASE" != stale ]] || published='2026-11-24T08:45:00Z'
        printf '{"total_count":1,"artifacts":[{"id":9001,"name":"nightly-ledger-window-1","expired":false,"created_at":"%s"}]}\n' "$published" ;;
    repos/buster14a/buster/actions/artifacts/9001/zip)
        if [[ "$CASE" == no-attempt ]]; then cat "$FIXTURES/empty-ledger.zip"; else cat "$FIXTURES/ledger.zip"; fi ;;
    repos/buster14a/buster/actions/workflows/9700x.yml/runs*)
        if [[ "$CASE" == api-failure ]]; then printf '{"message":"upstream unavailable"}'; exit 1; fi
        if [[ "$endpoint" == *created=2026-11-26T10:* ]]; then
            if [[ "$CASE" == new-admission ]]; then
                jq -s '{total_count:1,workflow_runs:[.[0] | .id=701 | .created_at="2026-11-26T10:00:00Z"]}' "$FIXTURES/run-1.json"
            else
                printf '{"total_count":0,"workflow_runs":[]}\n'
            fi
            exit 0
        fi
        if [[ "$endpoint" == *created=2026-11-26T* && "$CASE" != no-attempt ]]; then
            jq -s '{total_count:1,workflow_runs:.}' "$FIXTURES/run-1.json" > "$FIXTURES/list.json"
            case "$CASE" in
                cap) jq '.total_count=101' "$FIXTURES/list.json" ;;
                targeted) jq '.workflow_runs[0].display_title |= sub("snapshot";"backlog")' "$FIXTURES/list.json" ;;
                wrong-repository) jq '.workflow_runs[0].head_repository.id=42' "$FIXTURES/list.json" ;;
                hidden-admission) jq '.total_count=2 | .workflow_runs += [.workflow_runs[0] | .id=701 | .display_title=null]' "$FIXTURES/list.json" ;;
                *) cat "$FIXTURES/list.json" ;;
            esac
        else
            printf '{"total_count":0,"workflow_runs":[]}\n'
        fi ;;
    repos/buster14a/buster/actions/runs/700)
        if [[ "$CASE" == campaign-rerun-* ]]; then cat "$FIXTURES/campaign-rerun-2.json"; elif [[ "$CASE" == campaign-* ]]; then cat "$FIXTURES/campaign-run.json"; elif [[ "$CASE" == rerun || "$CASE" == inherited ]]; then cat "$FIXTURES/run-2.json"; else cat "$FIXTURES/run-1.json"; fi ;;
    repos/buster14a/buster/actions/runs/700/attempts/1)
        case "$CASE" in
            campaign-rerun-*) cat "$FIXTURES/campaign-rerun-1.json" ;;
            campaign-*) cat "$FIXTURES/campaign-run.json" ;;
            created-skew) jq '.created_at="2026-11-26T01:15:01Z"' "$FIXTURES/run-1.json" ;;
            wrong-run) jq '.id=701' "$FIXTURES/run-1.json" ;;
            wrong-attempt-metadata) jq '.run_attempt=2' "$FIXTURES/run-1.json" ;;
            wrong-target) jq '.head_sha="bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" | .head_branch=("nightly/"+.head_sha) | .display_title |= sub("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb")' "$FIXTURES/run-1.json" ;;
            invalid-created) jq '.created_at="not-a-date"' "$FIXTURES/run-1.json" ;;
            *) cat "$FIXTURES/run-1.json" ;;
        esac ;;
    repos/buster14a/buster/actions/runs/700/attempts/2)
        if [[ "$CASE" == campaign-rerun-* ]]; then cat "$FIXTURES/campaign-rerun-2.json"; else cat "$FIXTURES/run-2.json"; fi ;;
    repos/buster14a/buster/actions/runs/700/attempts/1/jobs*)
        if [[ "$CASE" == campaign-* ]]; then
            case "$CASE" in
                campaign-rerun-unavailable) printf '{"message":"earlier jobs unavailable"}'; exit 1 ;;
                campaign-rerun-latest-failed) jq '.jobs[-1].conclusion="success"' "$FIXTURES/campaign-rerun-jobs-1.json" ;;
                campaign-rerun-missing-finish) jq '(.jobs[] | select(.name == "Native measurement block (machine)")) |= del(.completed_at)' "$FIXTURES/campaign-rerun-jobs-1.json" ;;
                campaign-rerun-*) cat "$FIXTURES/campaign-rerun-jobs-1.json" ;;
                campaign-missing) jq 'del(.jobs[-1]) | .total_count=(.jobs|length)' "$FIXTURES/campaign-jobs.json" ;;
                campaign-late) jq '.jobs[-1].completed_at="2026-11-26T07:00:01Z"' "$FIXTURES/campaign-jobs.json" ;;
                campaign-skipped) jq '.jobs[-1].conclusion="skipped"' "$FIXTURES/campaign-jobs.json" ;;
                campaign-null-finish) jq '(.jobs[] | select(.name == "Native measurement block (machine)").completed_at)=null' "$FIXTURES/campaign-jobs.json" ;;
                campaign-missing-finish) jq '(.jobs[] | select(.name == "Native measurement block (machine)")) |= del(.completed_at)' "$FIXTURES/campaign-jobs.json" ;;
                campaign-reversed-times) jq '(.jobs[] | select(.name == "Native measurement block (machine)").completed_at)="2026-11-26T01:59:59Z"' "$FIXTURES/campaign-jobs.json" ;;
                campaign-summary-only) cat "$FIXTURES/jobs-1.json" ;;
                *) cat "$FIXTURES/campaign-jobs.json" ;;
            esac
        elif [[ "$CASE" == wrong-attempt ]]; then jq '.jobs[0].run_attempt=2' "$FIXTURES/jobs-1.json"; else cat "$FIXTURES/jobs-1.json"; fi ;;
    repos/buster14a/buster/actions/runs/700/attempts/2/jobs*)
        if [[ "$CASE" == campaign-rerun-* ]]; then
            case "$CASE" in
                campaign-rerun-latest-failed) jq '.jobs[-1].conclusion="failure"' "$FIXTURES/campaign-rerun-jobs-2.json" ;;
                campaign-rerun-wrong-attempt) jq '.jobs[-1].run_attempt=1' "$FIXTURES/campaign-rerun-jobs-2.json" ;;
                *) cat "$FIXTURES/campaign-rerun-jobs-2.json" ;;
            esac
        elif [[ "$CASE" == inherited ]]; then cat "$FIXTURES/jobs-1.json"; else cat "$FIXTURES/jobs-2.json"; fi ;;
    repos/buster14a/buster/actions/runs/700/artifacts*)
        if [[ "$CASE" == campaign-rerun-* ]]; then
            printf '{"total_count":2,"artifacts":[{"id":701,"name":"coverage-record-1","expired":false,"created_at":"2026-11-26T06:39:00Z"},{"id":702,"name":"coverage-record-2","expired":false,"created_at":"2026-11-26T07:20:00Z"}]}\n'
        elif [[ "$CASE" == campaign-* ]]; then
            printf '{"total_count":1,"artifacts":[{"id":701,"name":"coverage-record-1","expired":false,"created_at":"2026-11-26T07:20:00Z"}]}\n'
        elif [[ "$CASE" == bad-publication ]]; then
            printf '{"total_count":1,"artifacts":[{"id":701,"name":"coverage-record-1","expired":false,"created_at":"not-a-date"}]}\n'
        elif [[ "$CASE" == missing-record ]]; then
            printf '{"total_count":0,"artifacts":[]}\n'
        elif [[ "$CASE" == expired ]]; then
            printf '{"total_count":1,"artifacts":[{"id":701,"name":"coverage-record-1","expired":true,"created_at":"2026-11-26T01:55:00Z"}]}\n'
        elif [[ "$CASE" == rerun || "$CASE" == inherited ]]; then
            printf '{"total_count":2,"artifacts":[{"id":701,"name":"coverage-record-1","expired":false,"created_at":"2026-11-26T01:55:00Z"},{"id":702,"name":"coverage-record-2","expired":false,"created_at":"2026-11-26T02:30:00Z"}]}\n'
        else
            printf '{"total_count":1,"artifacts":[{"id":701,"name":"coverage-record-1","expired":false,"created_at":"2026-11-26T01:55:00Z"}]}\n'
        fi ;;
    repos/buster14a/buster/actions/artifacts/701/zip)
        if [[ "$CASE" == campaign-rerun-* ]]; then cat "$FIXTURES/campaign-rerun-record-1.zip"; elif [[ "$CASE" == campaign-* ]]; then cat "$FIXTURES/campaign-record.zip"; else cat "$FIXTURES/record-1.zip"; fi ;;
    repos/buster14a/buster/actions/artifacts/702/zip)
        if [[ "$CASE" == campaign-rerun-* ]]; then cat "$FIXTURES/campaign-rerun-record-2.zip"; else cat "$FIXTURES/record-2.zip"; fi ;;
    repos/buster14a/buster/contents/tools/ci/nightly.c*)
        if [[ "$CASE" == wrong-worker ]]; then jq '.sha="0000000000000000000000000000000000000000"' "$FIXTURES/worker.json"; else cat "$FIXTURES/worker.json"; fi ;;
    *) printf 'unexpected endpoint: %s\n' "$endpoint" >&2; exit 1 ;;
esac
SH
chmod +x "$work/bin/gh"
# A failed read's pause before it is tried again, logged instead of waited (#3873): a `sleep` on the collector's PATH.
mkdir "$work/sleeping"
printf '#!/bin/sh\necho "sleep $*" >> "$FIXTURES/calls.log"\n' > "$work/sleeping/sleep"
chmod +x "$work/sleeping/sleep"

run_case()
{
    local name=$1 expected=$2 status=0
    : > "$fixtures/calls.log"
    PATH="$work/sleeping:$PATH" FIXTURES="$fixtures" CASE="$name" GITHUB_REPOSITORY=buster14a/buster NIGHTLY_OBSERVE_GH="$work/bin/gh" NIGHTLY_OBSERVE_SINCE=2026-11-26 NIGHTLY_OBSERVE_NOW="$snapshot" NIGHTLY_OBSERVE_MAX_PAGES=1 NIGHTLY_OBSERVE_TEST_TOOL="$work/nightly" \
        bash tools/ci/nightly-observe.sh "$work/$name" > "$work/$name.log" 2>&1 || status=$?
    if [[ "$status" -ne "$expected" ]]; then cat "$work/$name.log" >&2; fail "$name returned $status, expected $expected"; fi
    [[ -s "$work/$name/report.md" ]] || fail "$name left no explicit report"
}

run_case complete 0
expect "$work/complete/report.md" 'complete-at-pin' 'exact full native record completes at the pin'
expect "$work/complete/observations.tsv" $'^attempt\t700\t1\t[0-9]+\t1001\t[0-9]+\t[0-9]+\tcomplete\tpresent\t[0-9]+\t2\t8$' 'attempt, native timestamps and worker window retained'
expect "$fixtures/calls.log" '/attempts/1/jobs' 'collection asks for the exact attempt jobs'
[[ -s "$work/complete/records/700-1.tsv" ]] || fail 'raw coverage record not retained'
expect "$work/complete/raw/ledger-coordinators.json" 'failure' 'fixture used a failed coordinator'
if grep -q '^sleep ' "$fixtures/calls.log"; then fail 'a collection whose reads all succeed paused'; fi
run_case created-skew 0
expect "$work/created-skew/report.md" 'complete-at-pin' 'attempt creation skew does not erase full native evidence'
expect "$work/created-skew/raw/run-700-1.json" '2026-11-26T01:15:01Z' 'original attempt creation retained unchanged'
cmp "$work/complete/attempts/700-1.tsv" "$work/created-skew/attempts/700-1.tsv" || fail 'normalized facts lost the canonical run creation'
run_case wrong-run 2
run_case wrong-attempt-metadata 2
run_case wrong-target 2
run_case invalid-created 2
for name in wrong-run wrong-attempt-metadata wrong-target invalid-created; do
    expect "$work/$name/notes.tsv" 'Attempt metadata disagrees with its run' 'true attempt metadata mismatch must remain unavailable'
done
run_case no-attempt 1
expect "$work/no-attempt/report.md" 'not-attempted' 'whole missing date is not success'
expect "$work/no-attempt/report.md" 'no pin and no snapshot admission' 'missing dates are not inferred from retained pins'
run_case targeted 1
expect "$work/targeted/report.md" 'not-attempted' 'targeted work supplies no full obligation'
run_case api-failure 2
expect "$work/api-failure/observations.tsv" $'^collection\t[0-9]+\t[0-9]+\tunavailable$' 'API failure stays explicit'
expect "$work/api-failure/requests.tsv" $'^runs-2026-11-26-1\t2\tfailed\t' 'a failed read is tried again'
[[ "$(grep -c '^sleep ' "$fixtures/calls.log")" -eq "$(grep -c $'\t1\tfailed\t' "$work/api-failure/requests.tsv")" ]] && ! grep -v -e '^sleep 1$' -e '^repos/' "$fixtures/calls.log" > /dev/null ||
    { cat "$fixtures/calls.log" >&2; fail 'each failed first read pauses 1 s before its second, and nothing else pauses'; }
run_case stale 2
run_case cap 2
run_case wrong-repository 2
run_case hidden-admission 2
run_case new-admission 2
run_case bad-publication 2
run_case wrong-attempt 2
run_case wrong-worker 2
run_case missing-record 2
run_case expired 2
run_case rerun 1
expect "$work/rerun/observations.tsv" $'^attempt\t700\t2\t' 'later rerun preserved'
expect "$fixtures/calls.log" '/attempts/2/jobs' 'latest jobs never substitute for earlier attempts'
[[ -s "$work/rerun/records/700-1.tsv" && -s "$work/rerun/records/700-2.tsv" ]] || fail 'rerun erased an original record'
run_case inherited 2
run_case campaign-complete 0
expect "$work/campaign-complete/report.md" 'complete-at-pin' 'all native blocks complete independently of later hosted reporting'
expect "$work/campaign-complete/observations.tsv" $'^attempt\t700\t1\t[0-9]+\t1100\t1795656000\t1795676400\tcomplete\tpresent\t' 'campaign timing uses actual hardware, not the hosted aggregate'
run_case campaign-missing 2
run_case campaign-skipped 2
run_case campaign-summary-only 2
run_case campaign-late 1
expect "$work/campaign-late/report.md" 'hardware outside the original window' 'a late block cannot use the hosted reporting grace'
run_case campaign-rerun-complete 0
expect "$work/campaign-rerun-complete/report.md" 'complete-at-pin' 'failed-job rerun reuses independently verified prior preparation and successful blocks'
expect "$work/campaign-rerun-complete/observations.tsv" $'^attempt\t700\t2\t[0-9]+\t1100\t1795656000\t1795676400\tcomplete\tpresent\t' 'rerun hardware timing retains the original preparation and current final block'
test "$(grep -c '^job' "$work/campaign-rerun-complete/attempts/700-2.tsv")" -eq 12 || fail 'rerun does not contain exactly the latest twelve hardware/aggregate jobs'
expect "$fixtures/calls.log" '/attempts/1/jobs' 'campaign rerun reads the first attempt independently'
expect "$fixtures/calls.log" '/attempts/2/jobs' 'campaign rerun reads the latest attempt independently'
run_case campaign-rerun-latest-failed 2
run_case campaign-rerun-wrong-attempt 2
run_case campaign-rerun-unavailable 2
for name in campaign-null-finish campaign-missing-finish campaign-reversed-times campaign-rerun-missing-finish; do
    run_case "$name" 2
    expect "$work/$name/notes.tsv" 'Native job timestamps are invalid' 'every successful native block needs valid ordered timestamps, including inherited jobs'
done

status=0
GITHUB_REPOSITORY=buster14a/buster bash tools/ci/nightly-observe.sh "$work/complete" > "$work/reused.log" 2>&1 || status=$?
[[ "$status" -ne 0 ]] || fail 'reused output directory accepted stale files'
workflow=.github/workflows/nightly-observe.yml
expect "$workflow" 'group: nightly-observe-.*github.run_id' 'scheduled observer needs its own run-id concurrency group'
expect "$workflow" 'actions: read' 'observer must read Actions evidence'
if grep -E 'actions: write|contents: write|runs-on:.*self-hosted|workflow_run:|needs:.*(prepare|window)' "$workflow" > /dev/null; then fail 'observer depends on coordinator or can mutate work'; fi
[[ "$(grep -c 'timezone: Europe/Madrid' "$workflow")" -eq 3 ]] || fail 'independent observer schedules changed without fixture update'
expect "$workflow" 'retention-days: 90' 'observer must retain original decisions and evidence'
printf 'nightly-observe: bounded collection and independent workflow fixtures passed\n'
