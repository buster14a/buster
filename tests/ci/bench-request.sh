#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Request policy and API-boundary fixtures. These tests use no network,
# candidate compiler build, benchmark run, or self-hosted runner.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$root"
work=$(mktemp -d)
cleanup()
{
    if [[ "${BENCH_FIXTURE_KEEP:-0}" == 1 ]]; then printf 'Retained offline fixtures: %s\n' "$work" >&2;
    else rm -rf -- "$work"; fi
}
trap cleanup EXIT
checks=0
# The cases' controller is one revision: its recipe reader compiles once, not once per case (#5464).
export BENCH_READER_CACHE="$work/reader-cache"
fail() { printf 'bench-request fixtures: %s\n' "$*" >&2; exit 1; }
checked() { checks=$((checks + 1)); }
has() { grep -Fx -- "$2" "$1" > /dev/null || { cat "$1" >&2; fail "$3"; }; checked; }
if [[ "$#" -gt 1 || ( "$#" -eq 1 && "$1" != --policy-only ) ]]; then
    fail 'usage: bash tests/ci/bench-request.sh [--policy-only]'
fi
# The sanitized build compiles beside the plain one and its self-test (#5464).
cc -std=c17 -O1 -g -Wall -Wextra -Werror -fno-strict-aliasing -fsanitize=address,undefined -fno-sanitize-recover=all tools/ci/bench.c -o "$work/bench-sanitize" &
sanitize_build=$!
cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing tools/ci/bench.c -o "$work/bench"
"$work/bench" --self-test --root "$root"
wait "$sanitize_build" || fail 'the sanitized bench build failed'
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1:abort_on_error=1} UBSAN_OPTIONS=halt_on_error=1 "$work/bench-sanitize" --self-test --root "$root"

command_case()
{
    local name=$1 body=$2 decision=$3 mode=${4:-} selector=${5:-}
    printf '%s' "$body" > "$work/body.txt"
    "$work/bench" command --body "$work/body.txt" --output "$work/command.txt"
    has "$work/command.txt" "decision=$decision" "$name: unexpected command decision"
    if [[ -n "$mode" ]]; then has "$work/command.txt" "mode=$mode" "$name: wrong mode"; fi
    if [[ -n "$selector" ]]; then has "$work/command.txt" "selector=$selector" "$name: wrong selector"; fi
}
command_case default /bench command selected -
command_case named '/bench import' command named import
command_case compare '/bench compare' command compare -
command_case full '/bench full' command full -
command_case terminal-lf $'/bench\n' command selected -
command_case terminal-crlf $'/bench import\r\n' command named import
command_case unrelated 'please look at this' ignore
command_case embedded 'please /bench' ignore
command_case quoted '> /bench' ignore
command_case shell '/bench import; touch injected' reject
command_case substitution '/bench $(touch injected)' reject
command_case extra-mode '/bench compare full' reject
command_case multiline $'/bench import\n/bench full' reject
command_case extra-blank-line $'/bench\n\n' reject
command_case unknown '/bench lexre' reject
command_case path '/bench ../../secret' reject
test ! -e injected || fail 'a command body was executed'
checked

now=1796040000
requested=$((now - 60))
reviewed=$((now - 120))
head=dddddddddddddddddddddddddddddddddddddddd
head_tree=eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee
base=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
base_tree=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
controller=cccccccccccccccccccccccccccccccccccccccc
key=1111111111111111111111111111111111111111111111111111111111111111
selection=2222222222222222222222222222222222222222222222222222222222222222
recipe=4444444444444444444444444444444444444444444444444444444444444444
cat > "$work/pristine.tsv" <<EOF
repository_id	1421805693
pr	42
comment_id	101
requester_id	1
requester_permission	write
author_id	2
state	open
draft	false
head_repository_id	1421805693
base_repository_id	1421805693
base_ref	main
head	$head
head_tree	$head_tree
base	$base
base_tree	$base_tree
controller	$controller
recipe	$recipe
selection	$selection
mode	selected
selector	-
requested_at	$requested
key	$key
EOF
reset_policy()
{
    cp "$work/pristine.tsv" "$work/facts.tsv"
    printf '1\t3\tAPPROVED\t%s\twrite\t%s\tfalse\n' "$head" "$reviewed" > "$work/reviews.tsv"
    : > "$work/history.tsv"
}
change_fact()
{
    local field=$1 value=$2
    awk -F '\t' -v OFS='\t' -v field="$field" -v value="$value" '$1 == field {$2=value} {print}' "$work/facts.tsv" > "$work/facts.tmp"
    mv "$work/facts.tmp" "$work/facts.tsv"
}
admission()
{
    local name=$1 expected=$2
    "$work/bench" admit --facts "$work/facts.tsv" --reviews "$work/reviews.tsv" --history "$work/history.tsv" --now "$now" --output "$work/decision.txt"
    has "$work/decision.txt" "admitted=$expected" "$name: unsafe or missing admission"
}
fact_case()
{
    reset_policy
    change_fact "$2" "$3"
    admission "$1" false
}
reset_policy
admission exact-approved-head true
for permission in read triage none; do fact_case "requester-$permission" requester_permission "$permission"; done
fact_case foreign-repository repository_id 1421805694
fact_case fork head_repository_id 7
fact_case foreign-base base_repository_id 7
fact_case closed state closed
fact_case draft draft true
fact_case retarget base_ref another-branch
fact_case expired requested_at "$((now - 7201))"
fact_case future requested_at "$((now + 1))"
reset_policy
: > "$work/reviews.tsv"
admission absent-review false
reset_policy
sed -i "s/$head/$base/" "$work/reviews.tsv"
admission review-of-another-revision false
reset_policy
printf '1\t2\tAPPROVED\t%s\twrite\t%s\tfalse\n' "$head" "$reviewed" > "$work/reviews.tsv"
admission author-self-approval false
for state in DISMISSED COMMENTED CHANGES_REQUESTED; do
    reset_policy
    printf '1\t3\t%s\t%s\twrite\t%s\tfalse\n' "$state" "$head" "$reviewed" > "$work/reviews.tsv"
    admission "unapproved-$state" false
done
reset_policy
printf '1\t3\tAPPROVED\t%s\tread\t%s\tfalse\n' "$head" "$reviewed" > "$work/reviews.tsv"
admission reviewer-demoted false
reset_policy
printf '1\t3\tAPPROVED\t%s\twrite\t%s\tfalse\n' "$head" "$((requested + 1))" > "$work/reviews.tsv"
admission approval-after-request false
reset_policy
printf '1\t2\tCOMMENTED\t%s\twrite\t%s\ttrue\n' "$head" "$reviewed" > "$work/reviews.tsv"
admission exact-separate-author-attestation true
reset_policy
printf '2\t4\tCHANGES_REQUESTED\t%s\twrite\t%s\tfalse\n' "$head" "$((reviewed + 1))" >> "$work/reviews.tsv"
admission outstanding-changes-requested false
reset_policy
printf '2\t3\tCHANGES_REQUESTED\t%s\twrite\t%s\tfalse\n' "$head" "$((reviewed + 1))" >> "$work/reviews.tsv"
admission reviewer-retracted-approval false
reset_policy
printf '%s\t42\t100\tselected\t%s\tpending\t%s\t%s\t%s\n' "$key" "$((requested - 1))" "$head" "$base" "$selection" > "$work/history.tsv"
admission duplicate-pending false
has "$work/decision.txt" 'decision=duplicate' 'identical pending work was not deduplicated'
reset_policy
printf '%s\t42\t101\tselected\t%s\tcompleted\t%s\t%s\t%s\n' "$key" "$requested" "$head" "$base" "$selection" > "$work/history.tsv"
admission replay-completed-comment false
reset_policy
change_fact mode full
printf '%s\t42\t100\tfull\t%s\tcompleted\t%s\t%s\t%s\n' "$key" "$((requested - 60))" "$base" "$base" "$selection" > "$work/history.tsv"
admission full-cooldown false
reset_policy
printf '%s\t42\t100\tselected\t%s\trunning\t%s\t%s\t%s\n' "$recipe" "$((requested - 1))" "$base" "$base" "$selection" > "$work/history.tsv"
admission competing-request true
has "$work/decision.txt" 'supersede=true' 'different current request did not supersede obsolete work'
reset_policy
printf '%s\t42\t102\tselected\t%s\trunning\t%s\t%s\t%s\n' "$recipe" "$((requested + 1))" "$head" "$base" "$selection" > "$work/history.tsv"
admission delayed-older-command false
reset_policy
printf '%s\t42\t102\tselected\t%s\tcompleted\t%s\t%s\t%s\n' "$recipe" "$requested" "$head" "$base" "$selection" > "$work/history.tsv"
admission same-second-older-command false
reset_policy
printf '%s\t42\t100\tselected\t%s\tpending\t%s\t%s\t%s\n' "$key" "$((now - 7201))" "$head" "$base" "$selection" > "$work/history.tsv"
admission expired-orphan-recovered true
has "$work/decision.txt" 'supersede=true' 'expired orphan receipt permanently blocked a new explicit request'

# Native revalidation must retain every piece of the admitted identity.
for field in head head_tree base base_tree controller recipe selection key base_ref; do
    reset_policy
    case "$field" in
        base_ref) value=other ;;
        recipe|selection|key) value=ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff ;;
        *) value=ffffffffffffffffffffffffffffffffffffffff ;;
    esac
    change_fact "$field" "$value"
    "$work/bench" current --request "$work/pristine.tsv" --facts "$work/facts.tsv" --reviews "$work/reviews.tsv" --now "$now" --output "$work/decision.txt"
    has "$work/decision.txt" 'admitted=false' "native revalidation accepted changed $field"
done
reset_policy
printf 'head\t%s\n' "$base" >> "$work/facts.tsv"
status=0
"$work/bench" admit --facts "$work/facts.tsv" --reviews "$work/reviews.tsv" --history "$work/history.tsv" --now "$now" --output "$work/decision.txt" > "$work/malformed.log" 2>&1 || status=$?
test "$status" -eq 2 || fail 'duplicate request fields were not malformed'
checked

if [[ "${1:-}" == --policy-only ]]; then
    printf 'bench-request fixtures: %s independent policy checks passed\n' "$checks"
    exit 0
fi

# The API/glue boundary fixtures below use a fake gh and local immutable Git
# history. No call may fall back to the real API or a self-hosted runner.
control="$work/control"
git -c init.templateDir= clone --shared --quiet --no-checkout "$root" "$control"
controller=$(git -C "$root" rev-parse HEAD)
git -C "$control" -c core.hooksPath=/dev/null checkout --quiet --detach "$controller"
git -C "$control" update-ref refs/heads/main "$controller"
cp "$root/tools/ci/bench-request.sh" "$control/tools/ci/bench-request.sh"
cp "$root/tools/ci/bench-run.c" "$control/tools/ci/bench-run.c"
if [[ -f "$root/tools/ci/bench-run.sh" ]]; then cp "$root/tools/ci/bench-run.sh" "$control/tools/ci/bench-run.sh"; fi
if [[ -f "$root/tools/ci/bench.c" ]]; then cp "$root/tools/ci/bench.c" "$control/tools/ci/bench.c"; fi
if [[ -f "$root/tools/ci/bench_test.c" ]]; then cp "$root/tools/ci/bench_test.c" "$control/tools/ci/bench_test.c"; fi
cp "$root"/.github/workflows/bench-*.yml "$control/.github/workflows/"
# The selector and the native recipes the plan reads are the controller's too.
cp "$root/tools/ci/changes.c" "$control/tools/ci/changes.c"
cp "$root/.github/workflows/9700x.yml" "$control/.github/workflows/9700x.yml"
# Tests must also work before the new controller files have been committed in
# the developer's checkout. Commit their exact bytes in this disposable repo;
# later readers can then recover the pinned code with real Git operations.
git -C "$control" add tools/ci/bench.c tools/ci/bench_test.c tools/ci/bench-request.sh tools/ci/bench-run.c tools/ci/bench-run.sh \
    tools/ci/changes.c .github/workflows/bench-*.yml .github/workflows/9700x.yml
controller_tree=$(git -C "$control" write-tree)
controller=$(GIT_AUTHOR_NAME=Fixture GIT_AUTHOR_EMAIL=fixture@example.invalid GIT_AUTHOR_DATE="@$reviewed +0000" \
    GIT_COMMITTER_NAME=Fixture GIT_COMMITTER_EMAIL=fixture@example.invalid GIT_COMMITTER_DATE="@$reviewed +0000" \
    git -C "$control" commit-tree "$controller_tree" -p "$controller" -m 'Offline pinned controller fixture')
git -C "$control" -c core.hooksPath=/dev/null checkout --quiet --detach "$controller"
git -C "$control" update-ref refs/heads/main "$controller"
base=$controller
base_tree=$(git -C "$control" rev-parse "$base^{tree}")
GIT_INDEX_FILE="$work/fixture.index" git -C "$control" read-tree "$base"
blob=$( { cat "$control/src/buster/compiler/import_benchmark.c"; printf '\n// Offline request fixture.\n'; } | git -C "$control" hash-object -w --stdin)
GIT_INDEX_FILE="$work/fixture.index" git -C "$control" update-index --cacheinfo "100644,$blob,src/buster/compiler/import_benchmark.c"
head_tree=$(GIT_INDEX_FILE="$work/fixture.index" git -C "$control" write-tree)
head=$(GIT_AUTHOR_NAME=Fixture GIT_AUTHOR_EMAIL=fixture@example.invalid GIT_AUTHOR_DATE="@$reviewed +0000" \
    GIT_COMMITTER_NAME=Fixture GIT_COMMITTER_EMAIL=fixture@example.invalid GIT_COMMITTER_DATE="@$reviewed +0000" \
    git -C "$control" commit-tree "$head_tree" -p "$base" -m 'Offline benchmark request fixture')
git -C "$control" update-ref refs/heads/candidate "$head"
fixtures="$work/api"
mkdir -p "$fixtures" "$work/bin"
created=$(date -u -d "@$requested" '+%Y-%m-%dT%H:%M:%SZ')
review_time=$(date -u -d "@$reviewed" '+%Y-%m-%dT%H:%M:%SZ')
jq -n --arg created "$created" '{action:"created",repository:{id:1421805693,full_name:"buster14a/buster",default_branch:"main"},
    issue:{number:42,state:"open",pull_request:{url:"https://api.github.com/repos/buster14a/buster/pulls/42"}},
    comment:{id:101,user:{id:1,login:"requester",type:"User"},body:"/bench import",created_at:$created,updated_at:$created}}' > "$fixtures/event.json"
jq '.comment + {issue_url:"https://api.github.com/repos/buster14a/buster/issues/42"}' "$fixtures/event.json" > "$fixtures/comment.json"
jq -n --arg head "$head" --arg base "$base" '{number:42,state:"open",draft:false,user:{id:2,login:"author",type:"User"},
    head:{sha:$head,ref:"candidate",repo:{id:1421805693,full_name:"buster14a/buster"}},
    base:{sha:$base,ref:"main",repo:{id:1421805693,full_name:"buster14a/buster"}}}' > "$fixtures/pr.json"
jq -n --arg head "$head" --arg submitted "$review_time" '[{id:1,user:{id:3,login:"reviewer",type:"User"},
    state:"APPROVED",commit_id:$head,submitted_at:$submitted,body:"Reviewed."}]' > "$fixtures/reviews.json"
jq -n --arg sha "$head" --arg tree "$head_tree" --arg base "$base" '{sha:$sha,tree:{sha:$tree},parents:[{sha:$base}]}' > "$fixtures/head.json"
jq -n --arg sha "$base" --arg tree "$base_tree" '{sha:$sha,tree:{sha:$tree},parents:[]}' > "$fixtures/base.json"
jq -n --arg sha "$controller" --arg created "$created" '{id:700,run_attempt:1,event:"issue_comment",workflow_id:1700,status:"completed",conclusion:"success",created_at:$created,
    head_sha:$sha,head_branch:"main",head_repository:{id:1421805693,full_name:"buster14a/buster"},
    repository:{id:1421805693,full_name:"buster14a/buster"},path:".github/workflows/bench-request.yml",actor:{id:1,login:"requester"}}' > "$fixtures/dispatcher.json"
printf '[]\n' > "$fixtures/comments.json"

cat > "$work/bin/gh" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
[[ "$1" == api ]] || { printf 'unexpected gh command\n' >&2; exit 99; }
shift
method=GET
endpoint=''
input=''
while [[ "$#" -gt 0 ]]; do
    case "$1" in
        -X|--method) method=$2; shift 2 ;;
        --input) input=$2; shift 2 ;;
        -H|--header) shift 2 ;;
        --silent) shift ;;
        -*) printf 'unexpected gh option: %s\n' "$1" >&2; exit 99 ;;
        *) [[ -z "$endpoint" ]] || { printf 'two gh endpoints\n' >&2; exit 99; }; endpoint=$1; shift ;;
    esac
done
printf '%s %s\n' "$method" "$endpoint" >> "$STATE/calls"
case "$method $endpoint" in
    'GET repos/buster14a/buster/pulls/42')
        count=$(( $(cat "$STATE/pr-count" 2>/dev/null || echo 0) + 1 ))
        printf '%s\n' "$count" > "$STATE/pr-count"
        if [[ "$CASE" == api-failure ]]; then printf '{"message":"unavailable"}\n'; exit 1; fi
        case "$CASE" in
            fork) jq '.head.repo.id=7' "$FIXTURES/pr.json" ;;
            closed) jq '.state="closed"' "$FIXTURES/pr.json" ;;
            draft) jq '.draft=true' "$FIXTURES/pr.json" ;;
            retarget) jq '.base.ref="other"' "$FIXTURES/pr.json" ;;
            changed-head)
                if [[ "$count" -gt 1 ]]; then jq '.head.sha=.base.sha' "$FIXTURES/pr.json"; else cat "$FIXTURES/pr.json"; fi ;;
            changed-base)
                if [[ "$count" -gt 1 ]]; then jq '.base.sha=.head.sha' "$FIXTURES/pr.json"; else cat "$FIXTURES/pr.json"; fi ;;
            queued-head) jq '.head.sha=.base.sha' "$FIXTURES/pr.json" ;;
            queued-base) jq '.base.sha=.head.sha' "$FIXTURES/pr.json" ;;
            admit-changed-head) jq '.head.sha=.base.sha' "$FIXTURES/pr.json" ;;
            admit-changed-base) jq '.base.sha=.head.sha' "$FIXTURES/pr.json" ;;
            *) cat "$FIXTURES/pr.json" ;;
        esac ;;
    'GET repos/buster14a/buster/issues/comments/101'|'GET repos/buster14a/buster/issues/comments/102')
        case "$CASE" in
            edited) jq '.updated_at="2026-11-30T15:00:00Z"' "$STATE/comment.json" ;;
            deleted) printf '{"message":"Not Found"}\n'; exit 1 ;;
            other-pr) jq '.issue_url="https://api.github.com/repos/buster14a/buster/issues/43"' "$STATE/comment.json" ;;
            changed-comment) jq '.body="/bench full"' "$STATE/comment.json" ;;
            *) cat "$STATE/comment.json" ;;
        esac ;;
    'GET repos/buster14a/buster/collaborators/'*'/permission')
        permission=write
        if [[ "$CASE" == unauthorized && "$endpoint" == */requester/permission ]]; then permission=read; fi
        if [[ "$CASE" == demoted-reviewer && "$endpoint" == */reviewer/permission ]]; then permission=read; fi
        jq -n --arg permission "$permission" '{permission:$permission}' ;;
    'GET repos/buster14a/buster/pulls/42/reviews?'*)
        case "$CASE" in
            no-review) printf '[]\n' ;;
            stale-review) jq --arg base "$BASE" '.[0].commit_id=$base' "$FIXTURES/reviews.json" ;;
            queued-head) jq --arg base "$BASE" '. += [.[0] | .id=2 | .user.id=4 | .user.login="another" | .commit_id=$base]' "$FIXTURES/reviews.json" ;;
            author-approval) jq '.[0].user={id:2,login:"author",type:"User"}' "$FIXTURES/reviews.json" ;;
            attestation) jq '.[0].state="COMMENTED" | .[0].user={id:2,login:"author",type:"User"} | .[0].body=("Reviewed for shared runner: "+.[0].commit_id)' "$FIXTURES/reviews.json" ;;
            weak-attestation) jq '.[0].state="COMMENTED" | .[0].body=("Reviewed for shared runner: "+.[0].commit_id+"\n")' "$FIXTURES/reviews.json" ;;
            changes-requested) jq '. += [.[0] | .id=2 | .user={id:4,login:"another",type:"User"} | .state="CHANGES_REQUESTED"]' "$FIXTURES/reviews.json" ;;
            *) cat "$FIXTURES/reviews.json" ;;
        esac ;;
    'GET repos/buster14a/buster/git/commits/'*)
        if [[ "${endpoint##*/}" == "$HEAD" ]]; then cat "$FIXTURES/head.json";
        elif [[ "${endpoint##*/}" == "$BASE" ]]; then cat "$FIXTURES/base.json";
        else printf 'unrecognized immutable commit\n' >&2; exit 99; fi ;;
    'GET repos/buster14a/buster/issues/42/comments?'*) cat "$STATE/comments.json" ;;
    'POST repos/buster14a/buster/issues/42/comments')
        [[ -n "$input" && -f "$input" ]] || exit 99
        cp "$input" "$STATE/written.json"
        jq --arg created "$CREATED" '. + {id:9001,created_at:$created,updated_at:$created,user:{id:41898282,login:"github-actions[bot]",type:"Bot"},issue_url:"https://api.github.com/repos/buster14a/buster/issues/42"}' "$input" > "$STATE/receipt.json"
        jq -s '.[0]+[.[1]]' "$STATE/comments.json" "$STATE/receipt.json" > "$STATE/comments.tmp"
        mv "$STATE/comments.tmp" "$STATE/comments.json"
        cat "$STATE/receipt.json" ;;
    'PATCH repos/buster14a/buster/issues/comments/9001')
        [[ -n "$input" && -f "$input" ]] || exit 99
        cp "$input" "$STATE/updated.json"
        jq --slurpfile update "$input" '.body=$update[0].body' "$STATE/receipt.json" > "$STATE/receipt.tmp"
        mv "$STATE/receipt.tmp" "$STATE/receipt.json"
        cat "$STATE/receipt.json" ;;
    'GET repos/buster14a/buster/issues/comments/9001') cat "$STATE/receipt.json" ;;
    'GET repos/buster14a/buster/actions/workflows/bench-request.yml') printf '{"id":1700}\n' ;;
    'GET repos/buster14a/buster/actions/runs/700/attempts/1')
        case "$CASE" in
            source-event) jq '.event="pull_request"' "$FIXTURES/dispatcher.json" ;;
            source-path) jq '.path=".github/workflows/9700x.yml"' "$FIXTURES/dispatcher.json" ;;
            source-workflow) jq '.workflow_id=1701' "$FIXTURES/dispatcher.json" ;;
            source-branch) jq '.head_branch="candidate"' "$FIXTURES/dispatcher.json" ;;
            source-repository) jq '.head_repository.id=7' "$FIXTURES/dispatcher.json" ;;
            source-attempt) jq '.run_attempt=2' "$FIXTURES/dispatcher.json" ;;
            source-sha) jq --arg sha "$HEAD" '.head_sha=$sha' "$FIXTURES/dispatcher.json" ;;
            source-actor) jq '.actor.id=8' "$FIXTURES/dispatcher.json" ;;
            source-failure) jq '.conclusion="failure"' "$FIXTURES/dispatcher.json" ;;
            *) cat "$FIXTURES/dispatcher.json" ;;
        esac ;;
    'GET repos/buster14a/buster/actions/runs/6990/attempts/1') jq '.id=6990' "$FIXTURES/dispatcher.json" ;;
    'GET repos/buster14a/buster/actions/runs/700/artifacts?'*)
        if [[ "$CASE" == missing-artifact ]]; then printf '{"total_count":0,"artifacts":[]}\n'; exit 0; fi
        jq -n --argjson size "$(stat -c %s "$STATE/request.zip")" '{total_count:1,artifacts:[{id:8001,name:"bench-request-700-1",size_in_bytes:$size,expired:false,workflow_run:{id:700}}]}' > "$STATE/artifacts.json"
        case "$CASE" in
            expired-artifact) jq '.artifacts[0].expired=true' "$STATE/artifacts.json" ;;
            ambiguous-artifact) jq '.total_count=2 | .artifacts += [.artifacts[0] | .id=8002]' "$STATE/artifacts.json" ;;
            wrong-run-artifact) jq '.artifacts[0].workflow_run.id=701' "$STATE/artifacts.json" ;;
            *) cat "$STATE/artifacts.json" ;;
        esac ;;
    'GET repos/buster14a/buster/actions/artifacts/8001/zip') cat "$STATE/request.zip" ;;
    'GET repos/buster14a/buster/actions/runs/6990/artifacts?'*)
        jq -n --argjson size "$(stat -c %s "$STATE/old-request.zip")" '{total_count:1,artifacts:[{id:7999,name:"bench-request-6990-1",size_in_bytes:$size,expired:false,workflow_run:{id:6990}}]}' ;;
    'GET repos/buster14a/buster/actions/artifacts/7999/zip') cat "$STATE/old-request.zip" ;;
    'GET repos/buster14a/buster/issues/comments/9000') cat "$STATE/older-receipt.json" ;;
    'GET repos/buster14a/buster/actions/runs/699')
        path=.github/workflows/bench-run.yml
        if [[ "$CASE" == older-nightly ]]; then path=.github/workflows/9700x.yml; fi
        jq -n --arg path "$path" '{id:699,run_attempt:1,event:"workflow_run",path:$path,workflow_id:1701,
            head_repository:{id:1421805693},repository:{id:1421805693},status:"in_progress",head_branch:"main",display_title:"Bench request 6990"}' ;;
    'POST repos/buster14a/buster/actions/runs/699/cancel') printf '{}\n' ;;
    'GET repos/buster14a/buster/actions/workflows/bench-run.yml') printf '{"id":1701}\n' ;;
    'GET repos/buster14a/buster/actions/runs/701/attempts/1') cat "$STATE/worker.json" ;;
    'GET repos/buster14a/buster/actions/runs/701/artifacts?'*)
        if [[ "$CASE" == absent-evidence ]]; then printf '{"total_count":0,"artifacts":[]}\n'; exit 0; fi
        cat "$STATE/result-artifacts.json" ;;
    'GET repos/buster14a/buster/actions/artifacts/8101/zip') cat "$STATE/result.zip" ;;
    *) printf 'unexpected offline API call: %s %s\n' "$method" "$endpoint" >&2; exit 99 ;;
esac
SH
chmod +x "$work/bin/gh"

probe="$work/probe"
mkdir "$probe"
cp "$fixtures/comment.json" "$probe/comment.json"
CASE=complete FIXTURES="$fixtures" STATE="$probe" HEAD="$head" BASE="$base" CREATED="$created" \
    BENCH_GH="$work/bin/gh" BENCH_TOOL="$work/bench" BENCH_NOW="$now" \
    GITHUB_REPOSITORY=buster14a/buster GITHUB_EVENT_NAME=issue_comment GITHUB_EVENT_PATH="$fixtures/event.json" \
    GITHUB_SHA="$controller" GITHUB_RUN_ATTEMPT=1 GITHUB_OUTPUT="$probe/outputs" \
    bash "$control/tools/ci/bench-request.sh" probe "$probe/out" > "$probe/log" 2>&1 || { cat "$probe/log" >&2; fail 'probe failed'; }
has "$probe/outputs" 'eligible=true' 'reviewed PR was not eligible in the probe'
probe_pin=$(sed -n 's/^revision_pin=//p' "$probe/outputs")
[[ "$probe_pin" =~ ^"$now":[0-9a-f]{64}$ ]] || fail 'probe did not pin the observed revision and time'
checked

request_case()
{
    local name=$1 accepted=$2 expected=${3:-0} body=${4:-/bench import} comment_id=${5:-101} status=0
    state="$work/request-$name"
    mkdir "$state"
    : > "$state/calls"
    : > "$state/outputs"
    : > "$state/summary"
    jq --arg body "$body" --argjson comment "$comment_id" '.comment.body=$body | .comment.id=$comment' "$fixtures/event.json" > "$state/event.json"
    jq '.comment + {issue_url:"https://api.github.com/repos/buster14a/buster/issues/42"}' "$state/event.json" > "$state/comment.json"
    cp "$fixtures/comments.json" "$state/comments.json"
    CASE="$name" FIXTURES="$fixtures" STATE="$state" HEAD="$head" BASE="$base" CREATED="$created" \
        BENCH_GH="$work/bin/gh" BENCH_TOOL="$work/bench" BENCH_NOW="$((now + 5))" BENCH_REMOTE="$control" BENCH_PROBE_PIN="$probe_pin" \
        GITHUB_REPOSITORY=buster14a/buster GITHUB_EVENT_NAME=issue_comment GITHUB_EVENT_PATH="$state/event.json" \
        GITHUB_SHA="$controller" GITHUB_RUN_ID=700 GITHUB_RUN_ATTEMPT=1 GITHUB_OUTPUT="$state/outputs" \
        GITHUB_STEP_SUMMARY="$state/summary" bash "$control/tools/ci/bench-request.sh" request "$state/out" > "$state/log" 2>&1 || status=$?
    if [[ "$status" -ne "$expected" ]]; then cat "$state/log" >&2; fail "$name: exit $status, expected $expected"; fi
    checked
    if [[ "$accepted" == true ]]; then
        has "$state/outputs" 'accepted=true' "$name: approved request not admitted"
        [[ -s "$state/out/request/request.tsv" && -s "$state/out/request/origin.tsv" && -s "$state/receipt.json" ]] || fail "$name: missing immutable request/receipt"
        has "$state/out/request/origin.tsv" $'resolved_at\t'"$now" "$name: request lost the probe time"
        checked
    else
        if grep -Fx 'accepted=true' "$state/outputs" > /dev/null || [[ -d "$state/out/request" ]]; then fail "$name: denied request was published"; fi
        checked
    fi
    if grep -E '^(POST|PATCH|DELETE) .*actions/' "$state/calls" > /dev/null; then fail "$name: request allocated or altered an Actions run"; fi
    checked
}
request_case complete true
request_case attestation true
for name in unauthorized fork closed draft retarget no-review stale-review author-approval weak-attestation changes-requested demoted-reviewer; do
    request_case "$name" false
    [[ -s "$state/written.json" ]] || fail "$name: denied request had no explanation"
    checked
done
for name in edited other-pr changed-comment changed-head changed-base api-failure; do request_case "$name" false 1; done
for name in queued-head queued-base; do
    request_case "$name" false
    jq -e '.body | contains("became stale before admission")' "$state/written.json" > /dev/null || fail "$name: changed pin had no stale explanation"
    checked
done
request_case typo false 0 '/bench lexre'
[[ -s "$state/written.json" ]] || fail 'an unknown selector had no helpful reply'
checked
request_case unrelated false 0 'ordinary discussion'
[[ ! -s "$state/calls" ]] || fail 'ordinary discussion reached API admission'
checked

# The published receipt supplies deduplication/cooldown history, never a user's
# imitation of its marker. Replayed comments must not create another request.
jq -s '.' "$work/request-complete/receipt.json" > "$fixtures/comments.json"
request_case replay false
request_case duplicate false 0 '/bench import' 102
jq '.[0].user={id:5,login:"impostor",type:"User"}' "$fixtures/comments.json" > "$fixtures/comments.tmp"
mv "$fixtures/comments.tmp" "$fixtures/comments.json"
request_case forged-receipt true
printf '[]\n' > "$fixtures/comments.json"

pack_request()
{
    rm -f "$state/request.zip"
    (cd "$state/payload" && zip -q "$state/request.zip" request.tsv selection.txt files.txt origin.tsv)
}
admit_case()
{
    local name=$1 expected=$2 mode=${3:-admit} status=0
    state="$work/admit-$name"
    mkdir "$state"
    : > "$state/calls"
    : > "$state/outputs"
    : > "$state/summary"
    cp "$fixtures/comment.json" "$state/comment.json"
    cp "$work/request-complete/receipt.json" "$state/receipt.json"
    jq -s '.' "$state/receipt.json" > "$state/comments.json"
    cp -R "$work/request-complete/out/request" "$state/payload"
    case "$name" in
        bad-origin) sed -i $'s/^dispatcher_run\t700$/dispatcher_run\t701/' "$state/payload/origin.tsv" ;;
        bad-request) sed -i "s/$head/$base/" "$state/payload/request.tsv" ;;
        bad-selection) printf 'measure=all\n' >> "$state/payload/selection.txt" ;;
        bad-recipe)
            sed -i $'s/^recipe\t.*/recipe\tffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff/' "$state/payload/request.tsv"
            digest=$(sha256sum "$state/payload/request.tsv" | cut -d' ' -f1)
            sed -i "s/^request_sha256.*/request_sha256\t$digest/" "$state/payload/origin.tsv" ;;
        oversized-member) truncate -s 262145 "$state/payload/files.txt" ;;
        fake-receipt) jq '.user={id:8,login:"impostor",type:"User"}' "$state/receipt.json" > "$state/receipt.tmp"; mv "$state/receipt.tmp" "$state/receipt.json" ;;
        another-receipt) jq '.issue_url="https://api.github.com/repos/buster14a/buster/issues/43"' "$state/receipt.json" > "$state/receipt.tmp"; mv "$state/receipt.tmp" "$state/receipt.json" ;;
        newer-request)
            jq --arg epoch "$requested" --arg newer "$((requested + 1))" '. += [.[0] | .id=9002 | .body |= (gsub("\\t101\\t";"\t102\t") | gsub("\\t"+$epoch+"\\t";"\t"+$newer+"\t"))]' "$state/comments.json" > "$state/comments.tmp"
            mv "$state/comments.tmp" "$state/comments.json" ;;
    esac
    pack_request
    case "$name" in
        extra-member) printf 'untrusted\n' > "$state/payload/extra"; (cd "$state/payload" && zip -q "$state/request.zip" extra) ;;
        duplicate-member)
            cp "$state/payload/request.tsv" "$state/payload/request.xsv"
            (cd "$state/payload" && zip -q "$state/request.zip" request.xsv)
            LC_ALL=C sed -i 's/request.xsv/request.tsv/g' "$state/request.zip" ;;
        traversal-member)
            printf 'untrusted\n' > "$state/traversal"
            (cd "$state/payload" && zip -q "$state/request.zip" ../traversal) ;;
    esac
    CASE="$name" FIXTURES="$fixtures" STATE="$state" HEAD="$head" BASE="$base" CREATED="$created" \
        BENCH_GH="$work/bin/gh" BENCH_TOOL="$work/bench" BENCH_NOW="$now" BENCH_REMOTE="$control" \
        GITHUB_REPOSITORY=buster14a/buster GITHUB_EVENT_NAME=workflow_run \
        GITHUB_SHA="$controller" GITHUB_RUN_ID=701 GITHUB_RUN_ATTEMPT=1 GITHUB_OUTPUT="$state/outputs" \
        GITHUB_STEP_SUMMARY="$state/summary" bash "$control/tools/ci/bench-request.sh" "$mode" "$state/out" 700 1 > "$state/log" 2>&1 || status=$?
    if grep -F 'unexpected offline API call:' "$state/log" > /dev/null; then cat "$state/log" >&2; fail "$name: fixture is missing an API boundary"; fi
    if [[ "$expected" == true ]]; then
        [[ "$status" -eq 0 ]] || { cat "$state/log" >&2; fail "$name: admission failed with $status"; }
        has "$state/outputs" 'admitted=true' "$name: valid immutable request was not admitted"
        [[ -s "$state/out/matrix.json" ]] || fail "$name: admitted without a selection plan"
        jq -e '(.include | type == "array") and (.include | length) > 0' "$state/out/matrix.json" > /dev/null || fail "$name: no native groups"
        checked
    else
        if grep -Fx 'admitted=true' "$state/outputs" > /dev/null || [[ -f "$state/out/matrix.json" ]]; then cat "$state/log" >&2; fail "$name: untrusted/stale request was admitted"; fi
        checked
    fi
    if grep -E '^(POST|PATCH|DELETE) ' "$state/calls" > /dev/null; then fail "$name: read-only admission wrote to GitHub"; fi
    checked
}
admit_case complete true
for name in source-event source-path source-workflow source-branch source-repository source-attempt source-sha source-actor source-failure \
    missing-artifact expired-artifact ambiguous-artifact wrong-run-artifact bad-origin bad-request bad-selection bad-recipe \
    extra-member duplicate-member traversal-member oversized-member fake-receipt another-receipt \
    admit-changed-head admit-changed-base closed draft fork retarget no-review demoted-reviewer newer-request; do
    admit_case "$name" false
done

worker_stage()
{
    local name=$1 operation=$2 expected=$3 status=0
    state="$work/$operation-$name"
    mkdir "$state"
    : > "$state/calls"
    : > "$state/outputs"
    : > "$state/summary"
    cp "$fixtures/comment.json" "$state/comment.json"
    cp "$work/request-complete/receipt.json" "$state/receipt.json"
    cp -R "$work/request-complete/out/request" "$state/payload"
    pack_request
    if [[ "$operation" == preflight || "$name" == another-worker ]]; then
        bound=701
        if [[ "$name" == another-worker ]]; then bound=702; fi
        jq --arg bound "$bound" '.body += ("\n<!-- buster-bench-worker\t"+$bound+" -->\n")' "$state/receipt.json" > "$state/receipt.tmp"
        mv "$state/receipt.tmp" "$state/receipt.json"
    fi
    jq -s '.' "$state/receipt.json" > "$state/comments.json"
    if [[ "$name" == older-optional || "$name" == older-nightly ]]; then
        jq '. += [.[0] | .id=9000 | .body |= (gsub("\\t101\\t";"\t100\t") + "\n<!-- buster-bench-worker\t699 -->\n")]' "$state/comments.json" > "$state/comments.tmp"
        mv "$state/comments.tmp" "$state/comments.json"
        jq '.[1]' "$state/comments.json" > "$state/older-receipt.json"
        cp -R "$state/payload" "$state/old-payload"
        sed -i $'s/^comment_id\t101$/comment_id\t100/' "$state/old-payload/request.tsv"
        digest=$(sha256sum "$state/old-payload/request.tsv" | cut -d' ' -f1)
        sed -i -e $'s/^dispatcher_run\t700$/dispatcher_run\t6990/' -e $'s/^receipt\t9001$/receipt\t9000/' \
            -e "s/^request_sha256.*/request_sha256\t$digest/" "$state/old-payload/origin.tsv"
        (cd "$state/old-payload" && zip -q "$state/old-request.zip" request.tsv selection.txt files.txt origin.tsv)
    fi
    CASE="$name" FIXTURES="$fixtures" STATE="$state" HEAD="$head" BASE="$base" CREATED="$created" \
        BENCH_GH="$work/bin/gh" BENCH_TOOL="$work/bench" BENCH_NOW="$now" BENCH_REMOTE="$control" \
        GITHUB_REPOSITORY=buster14a/buster GITHUB_EVENT_NAME=workflow_run \
        GITHUB_SHA="$controller" GITHUB_RUN_ID=701 GITHUB_RUN_ATTEMPT=1 GITHUB_OUTPUT="$state/outputs" \
        GITHUB_STEP_SUMMARY="$state/summary" bash "$control/tools/ci/bench-request.sh" "$operation" "$state/out" 700 1 > "$state/log" 2>&1 || status=$?
    if grep -F 'unexpected offline API call:' "$state/log" > /dev/null; then cat "$state/log" >&2; fail "$operation/$name: missing fixture endpoint"; fi
    if [[ "$operation" == claim ]]; then
        [[ "$status" -eq 0 ]] || { cat "$state/log" >&2; fail "$name: claim failed"; }
        has "$state/outputs" "admitted=$expected" "$name: incorrect worker claim"
        if [[ "$expected" == true ]]; then
            [[ -f "$state/updated.json" ]] || fail 'successful claim did not bind the receipt'
            jq -e '.body | contains("<!-- buster-bench-worker\t701 -->")' "$state/updated.json" > /dev/null || fail 'receipt lacks exact worker binding'
            checked
        else
            [[ ! -f "$state/updated.json" ]] || fail 'denied worker overwrote another worker receipt'
            checked
        fi
    else
        if [[ "$expected" == true ]]; then [[ "$status" -eq 0 ]] || { cat "$state/log" >&2; fail "$name: preflight failed"; };
        else [[ "$status" -ne 0 ]] || fail "$name: preflight admitted unsafe worker"; fi
        checked
        if grep -E '^(POST|PATCH|DELETE) ' "$state/calls" > /dev/null; then fail "$name: native preflight used writer operations"; fi
        checked
    fi
    if [[ "$name" == older-optional ]]; then
        has "$state/calls" 'POST repos/buster14a/buster/actions/runs/699/cancel' 'obsolete optional worker was not superseded'
    elif grep -E '^POST .*actions/.*/cancel$' "$state/calls" > /dev/null; then
        fail "$name: cancelled a nightly or unrelated run"
    else checked; fi
}
worker_stage complete claim true
worker_stage another-worker claim false
worker_stage older-optional claim true
worker_stage older-nightly claim true
worker_stage complete preflight true
worker_stage another-worker preflight false
worker_stage closed preflight false
worker_stage demoted-reviewer preflight false
worker_stage admit-changed-head preflight false

# Benchpress supplies bsdtar but no unzip. Trap any direct unzip call while
# exercising the native reader's list and stream interface against a real ZIP.
mkdir "$work/native-bin"
fixture_unzip=$(command -v unzip)
cat > "$work/native-bin/bsdtar" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
case "$1" in
    -tf) exec "$FIXTURE_UNZIP" -Z1 "$2" ;;
    -xOf) exec "$FIXTURE_UNZIP" -p "$2" "$3" ;;
    *) exit 99 ;;
esac
SH
cat > "$work/native-bin/unzip" <<'SH'
#!/usr/bin/env bash
printf 'direct unzip invocation on the native runner\n' >&2
exit 127
SH
chmod +x "$work/native-bin/bsdtar" "$work/native-bin/unzip"
PATH="$work/native-bin:$PATH" FIXTURE_UNZIP="$fixture_unzip" worker_stage bsdtar-only preflight true

# Frozen result data is validated again by the hosted writer. Source code is
# never executed, and arbitrary Markdown members are never consumed.
report_case()
{
    local name=$1 expected=$2 status=0
    state="$work/report-$name"
    mkdir -p "$state/result/import"
    : > "$state/calls"
    : > "$state/outputs"
    : > "$state/summary"
    cp "$fixtures/comment.json" "$state/comment.json"
    jq '.body += "\n<!-- buster-bench-worker\t701 -->\n"' "$work/request-complete/receipt.json" > "$state/receipt.json"
    jq -s '.' "$state/receipt.json" > "$state/comments.json"
    cp -R "$work/request-complete/out/request" "$state/payload"
    pack_request
    jq -n --arg sha "$controller" '{id:701,run_attempt:1,workflow_id:1701,path:".github/workflows/bench-run.yml",event:"workflow_run",
        head_branch:"main",head_sha:$sha,head_repository:{id:1421805693},repository:{id:1421805693},status:"completed",conclusion:"success",display_title:"Bench request 700"}' > "$state/worker.json"
    cat > "$state/result/import/timing.txt" <<'TIMING'
time-runs: completed warmups: rounds=1 slots=1
run 1 list 1: 9.000000 ms wall, 8.000 ms user, 0.000 ms system, 1 KiB wait4 peak, 0 minor faults, 0 major, 0 user cycles, 0 instructions, status 0
run 2 list 1: 10.000000 ms wall, 8.000 ms user, 0.000 ms system, 1 KiB wait4 peak, 0 minor faults, 0 major, 0 user cycles, 0 instructions, status 0
run 3 list 1: 11.000000 ms wall, 8.000 ms user, 0.000 ms system, 1 KiB wait4 peak, 0 minor faults, 0 major, 0 user cycles, 0 instructions, status 0
time-runs: done, 0 failed processes
TIMING
    jq -n --rawfile request "$state/payload/request.tsv" --arg tree "$base_tree" \
        --arg timing_hash "$(sha256sum "$state/result/import/timing.txt" | cut -d' ' -f1)" --argjson timing_bytes "$(stat -c %s "$state/result/import/timing.txt")" '
        ($request | split("\n") | map(select(length > 0) | split("\t") | {key:.[0],value:.[1]}) | from_entries) as $r |
        {version:1,key:$r.key,pr:($r.pr|tonumber),group:"block-0",head:$r.head,head_tree:$r.head_tree,base:$r.base,base_tree:$r.base_tree,
         controller:$r.controller,control_tree:$tree,recipe:$r.recipe,selection:$r.selection,mode:$r.mode,
         status:"complete",exit_status:0,metrics:[{group:"import",status:"complete",metric:"complete recipe wall time",unit:"ms",
         direction:"lower is better",verdict:"descriptive_only",values:{head:{samples:3,median:10,min:9,max:11}},
         timing_path:"import/timing.txt",timing_sha256:$timing_hash,timing_bytes:$timing_bytes,
         limitations:["Includes recipe startup, validation, internal repetitions and external reference tools",
             "One host and one build layout; repeated runs are not independent layouts",
             "Host lock and process snapshots do not establish uncontaminated isolation; isolation remains unknown",
             "The A/A difference is descriptive; this recipe has no calibrated stability threshold",
             "Observed ranges are not confidence intervals; no calibrated regression budget is applied"]}]}' > "$state/result/record.json"
    case "$name" in
        hosted-runtime) jq '.bundle_runtime_sha256=("d" * 64)' "$state/result/record.json" > "$state/result/record.tmp" ;;
        invalid-runtime) jq '.bundle_runtime_sha256=false' "$state/result/record.json" > "$state/result/record.tmp" ;;
        wrong-head) jq --arg head "$base" '.head=$head' "$state/result/record.json" > "$state/result/record.tmp" ;;
        wrong-tree) jq '.control_tree="ffffffffffffffffffffffffffffffffffffffff"' "$state/result/record.json" > "$state/result/record.tmp" ;;
        malformed-metric) jq '.metrics[0].values.head.median="<script>unsafe</script>"' "$state/result/record.json" > "$state/result/record.tmp" ;;
        false-median) jq '.metrics[0].values.head.median=10.5' "$state/result/record.json" > "$state/result/record.tmp" ;;
        duplicate-metric) jq '.metrics += [.metrics[0]]' "$state/result/record.json" > "$state/result/record.tmp" ;;
        failed-build) jq '.status="invalid_incomplete" | .exit_status=1 | .metrics=[]' "$state/result/record.json" > "$state/result/record.tmp" ;;
        missing-timing) rm "$state/result/import/timing.txt" ;;
        changed-timing) printf 'run 4 list 1: 1 ms wall, status 0\n' >> "$state/result/import/timing.txt" ;;
        worker-failure) jq '.conclusion="failure"' "$state/worker.json" > "$state/worker.tmp"; mv "$state/worker.tmp" "$state/worker.json" ;;
        duplicate-worker) jq '.body |= sub("worker\\t701";"worker\t702")' "$state/receipt.json" > "$state/receipt.tmp"; mv "$state/receipt.tmp" "$state/receipt.json" ;;
    esac
    if [[ -f "$state/result/record.tmp" ]]; then mv "$state/result/record.tmp" "$state/result/record.json"; fi
    printf 'NEVER RENDER THIS UNTRUSTED MARKDOWN\n' > "$state/result/report.md"
    (cd "$state/result" && zip -qr "$state/result.zip" .)
    result_key=$(awk -F '\t' '$1 == "key" {print $2}' "$state/payload/request.tsv")
    jq -n --arg name "bench-result-$result_key-block-0-1" --argjson size "$(stat -c %s "$state/result.zip")" \
        '{total_count:1,artifacts:[{id:8101,name:$name,expired:false,size_in_bytes:$size,workflow_run:{id:701}}]}' > "$state/result-artifacts.json"
    CASE="$name" FIXTURES="$fixtures" STATE="$state" HEAD="$head" BASE="$base" CREATED="$created" \
        BENCH_GH="$work/bin/gh" BENCH_TOOL="$work/bench" BENCH_NOW="$now" BENCH_REMOTE="$control" \
        GITHUB_REPOSITORY=buster14a/buster GITHUB_EVENT_NAME=workflow_run \
        GITHUB_SHA="$controller" GITHUB_RUN_ID=702 GITHUB_RUN_ATTEMPT=1 GITHUB_OUTPUT="$state/outputs" \
        GITHUB_STEP_SUMMARY="$state/summary" bash "$control/tools/ci/bench-request.sh" report "$state/out" 701 1 > "$state/log" 2>&1 || status=$?
    if [[ "$status" -ne 0 ]]; then cat "$state/log" >&2; fail "$name: report failed with $status"; fi
    checked
    if [[ "$expected" == untouched ]]; then
        [[ ! -f "$state/updated.json" ]] || fail 'duplicate worker overwrote the actual worker result'
        checked
    else
        [[ -s "$state/updated.json" ]] || { cat "$state/log" >&2; fail "$name: no result comment"; }
        jq -e --arg outcome "Outcome: **$expected**" '.body | contains($outcome)' "$state/updated.json" > /dev/null || { cat "$state/log" "$state/updated.json" >&2; fail "$name: wrong outcome"; }
        checked
        jq -e '.body | contains("NEVER RENDER THIS UNTRUSTED MARKDOWN") | not' "$state/updated.json" > /dev/null || fail 'raw candidate Markdown reached a privileged comment'
        checked
        if [[ "$name" == closed || "$name" == edited || "$name" == deleted ]]; then
            jq -e '.body | contains("**Stale:**")' "$state/updated.json" > /dev/null || fail "$name: historical result lacks stale warning"
            checked
        fi
        if [ "$name" = hosted-runtime ]; then
            jq -e '.body | contains("Verified installed runtime SHA-256 `" + ("d" * 64) + "`.")' "$state/updated.json" > /dev/null ||
                fail 'report omitted the installed bundle identity'
            checked
        fi
    fi
    if grep -E '^(POST|DELETE) ' "$state/calls" > /dev/null; then fail "$name: report created a new comment or allocated work"; fi
    checked
}
report_case complete completed
report_case hosted-runtime completed
for name in absent-evidence invalid-runtime wrong-head wrong-tree malformed-metric false-median duplicate-metric failed-build missing-timing changed-timing worker-failure; do report_case "$name" failed; done
report_case duplicate-worker untouched
for name in closed edited deleted; do report_case "$name" completed; done

# These workflow assertions pin the privilege boundary independently of the
# API helpers. Mutants demonstrate that the assertions reject a widened gate,
# writer credentials on native jobs, or removal of the final trust check.
workflow_job()
{
    awk -v job="$2" '$0 == "  " job ":" {copy=1; next} copy && /^  [^ ]/ {exit} copy {print}' "$1"
}
workflow_policy()
{
    local directory=$1 native install prepare probe request triggers report
    native=$(workflow_job "$directory/bench-run.yml" native)
    install=$(workflow_job "$directory/bench-run.yml" install-zen5)
    prepare=$(workflow_job "$directory/bench-run.yml" prepare-zen5)
    probe=$(workflow_job "$directory/bench-request.yml" probe)
    request=$(workflow_job "$directory/bench-request.yml" request)
    report=$(workflow_job "$directory/bench-report.yml" report)
    [[ -n "$native" && -n "$probe" && -n "$request" && -n "$report" ]] || return 1
    [[ "$native" == *"needs.claim.outputs.admitted == 'true'"* ]] || return 1
    [[ "$native" == *'needs: [resolve, claim, install-zen5]'* ]] || return 1
    [[ "$native" == *"(needs.resolve.outputs.bundle != 'true' || needs.install-zen5.result == 'success')"* ]] || return 1
    [[ "$prepare" == *"if: needs.claim.outputs.admitted == 'true' && needs.resolve.outputs.bundle == 'true'"* ]] || return 1
    [[ "$prepare" == *'uses: ./.github/workflows/prepare-zen5-bundle.yml'* ]] || return 1
    [[ "$install" == *"if: needs.prepare-zen5.result == 'success'"* ]] || return 1
    [[ "$install" == *'ref: ${{ needs.resolve.outputs.controller }}'* && "$install" == *'persist-credentials: false'* ]] || return 1
    [[ "$install" == *'run: bash tools/ci/bench-request.sh preflight '* ]] || return 1
    [[ "$native" == *'group: buster-9700x-service-dispatch'* ]] || return 1
    [[ "$native" == *'max-parallel: 1'* ]] || return 1
    [[ "$native" == *'ref: ${{ needs.resolve.outputs.controller }}'* ]] || return 1
    [[ "$native" == *'persist-credentials: false'* ]] || return 1
    [[ "$native" == *'run: bash tools/ci/bench-request.sh preflight '* ]] || return 1
    if grep -E ':[[:space:]]*write([[:space:]]|$)|secrets\.|persist-credentials: true' <<< "$native$install$prepare" > /dev/null; then return 1; fi
    [[ "$probe" != *'concurrency:'* ]] || return 1
    [[ "$request" == *'needs: probe'* && "$request" == *'if: needs.probe.outputs.eligible == '\''true'\'''* ]] || return 1
    [[ "$probe" == *'revision_pin: ${{ steps.probe.outputs.revision_pin }}'* ]] || return 1
    [[ "$request" == *'BENCH_PROBE_PIN: ${{ needs.probe.outputs.revision_pin }}'* ]] || return 1
    [[ "$request" == *'buster-fast-9700x-admission-pr-'* ]] || return 1
    [[ "$report" == *'runs-on: ubuntu-26.04'* && "$report" != *'self-hosted'* ]] || return 1
    triggers=$(awk '/^on:$/ {copy=1; next} copy && /^[^[:space:]#]/ {exit} copy {print}' "$directory/bench-run.yml")
    [[ "$triggers" == *'workflow_run:'* ]] || return 1
    if grep -E '^  (pull_request|pull_request_target|merge_group|push|schedule):' <<< "$triggers" > /dev/null; then return 1; fi
    triggers=$(awk '/^on:$/ {copy=1; next} copy && /^[^[:space:]#]/ {exit} copy {print}' "$directory/bench-request.yml")
    [[ "$triggers" == *'issue_comment:'* && "$triggers" != *'workflow_run:'* ]] || return 1
    return 0
}
workflow_policy "$root/.github/workflows" || fail 'optional workflow privilege boundary changed'
checked
workflow_mutant()
{
    local name=$1 file=$2 expression=$3
    mkdir "$work/mutant-$name"
    cp "$root"/.github/workflows/bench-*.yml "$work/mutant-$name/"
    sed -i "$expression" "$work/mutant-$name/$file"
    cmp -s "$root/.github/workflows/$file" "$work/mutant-$name/$file" && fail "$name: mutation did not change workflow"
    if workflow_policy "$work/mutant-$name"; then fail "$name: unsafe workflow mutant was accepted"; fi
    checked
}
workflow_mutant native-writer bench-run.yml '/^  native:/,$s/pull-requests: read/pull-requests: write/'
workflow_mutant persisted-token bench-run.yml '/^  native:/,$s/persist-credentials: false/persist-credentials: true/'
workflow_mutant no-preflight bench-run.yml 's@run: bash tools/ci/bench-request.sh preflight .*@run: true@'
workflow_mutant bypass-claim bench-run.yml "/^  native:/,\$s/needs.claim.outputs.admitted == 'true'/true/"
workflow_mutant bypass-install bench-run.yml "/^  native:/,\$s/needs.install-zen5.result == 'success'/true/"
workflow_mutant install-without-producer bench-run.yml "s/if: needs.prepare-zen5.result == 'success'/if: true/"
workflow_mutant candidate-control bench-run.yml '/^  native:/,$s/needs.resolve.outputs.controller/github.event.pull_request.head.sha/'
workflow_mutant automatic-hardware bench-run.yml '/^on:$/a\  pull_request: {}'
workflow_mutant bypass-probe bench-request.yml "s/if: needs.probe.outputs.eligible == 'true'/if: true/"
workflow_mutant no-probe-pin bench-request.yml '/BENCH_PROBE_PIN:/d'
workflow_mutant untrusted-pending-slot bench-request.yml '/^  probe:$/a\    concurrency: unsafe-pr-slot'
workflow_mutant hardware-reporter bench-report.yml 's/runs-on: ubuntu-26.04/runs-on: self-hosted/'

# The old required predicate remains independently hosted: optional benchmark
# requests add neither a success requirement nor an exemption for failed tests.
cc -std=c17 -O2 -Wall -Wextra -Werror tools/ci/qualification.c -o "$work/qualification"
for event in pull_request merge_group; do
    fuzz=skipped
    coverage=skipped
    if [[ "$event" == merge_group ]]; then fuzz=success; coverage=success; fi
    EVENT_NAME="$event" PR_DRAFT=false CODE_CHANGED=true PURPOSE='' HARDWARE=skip CHANGES_RESULT=success \
        SIZE_RESULT=success DCO_RESULT=success EVIDENCE_RESULT=success GLUE_RESULT=success GLUE_SELECTED=true ANALYZER_RESULT=success \
        PERFORMANCE_RESULT=success PERFORMANCE_SELECTED=true \
        TEST_RESULT=success WAVEFRONT_RESULT=success FUZZ_RESULT="$fuzz" BENCHMARK_RESULT=skipped COVERAGE_RESULT="$coverage" \
        "$work/qualification" > "$work/qualification.log" 2>&1 || fail "$event: hosted correctness unexpectedly required hardware"
    checked
    if EVENT_NAME="$event" PR_DRAFT=false CODE_CHANGED=true PURPOSE='' HARDWARE=skip CHANGES_RESULT=success \
        SIZE_RESULT=success DCO_RESULT=success EVIDENCE_RESULT=success GLUE_RESULT=success GLUE_SELECTED=true ANALYZER_RESULT=success \
        PERFORMANCE_RESULT=success PERFORMANCE_SELECTED=true \
        TEST_RESULT=failure WAVEFRONT_RESULT=success FUZZ_RESULT="$fuzz" BENCHMARK_RESULT=skipped COVERAGE_RESULT="$coverage" \
        "$work/qualification" > "$work/qualification.log" 2>&1; then fail "$event: failed hosted tests were excused"; fi
    checked
    # The wavefront gates count with the rows (#5466): failed or skipped beside passing rows, they fail it too.
    for wavefront in failure skipped; do
        if EVENT_NAME="$event" PR_DRAFT=false CODE_CHANGED=true PURPOSE='' HARDWARE=skip CHANGES_RESULT=success \
            SIZE_RESULT=success DCO_RESULT=success EVIDENCE_RESULT=success GLUE_RESULT=success GLUE_SELECTED=true ANALYZER_RESULT=success \
            PERFORMANCE_RESULT=success PERFORMANCE_SELECTED=true \
            TEST_RESULT=success WAVEFRONT_RESULT="$wavefront" FUZZ_RESULT="$fuzz" BENCHMARK_RESULT=skipped COVERAGE_RESULT="$coverage" \
            "$work/qualification" > "$work/qualification.log" 2>&1; then fail "$event: wavefront gates $wavefront were excused"; fi
        checked
    done
done

printf 'bench-request fixtures: %s independent policy and request-boundary checks passed\n' "$checks"
