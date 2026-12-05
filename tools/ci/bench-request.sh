#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Hosted API/Git glue for #1432. Policy is bench.c; candidate files are never
# executed here. The native worker receives data, a read-only token, and exact
# reviewed commits. BENCH_GH/NOW/REMOTE exist for the offline fixtures.
set -euo pipefail
shopt -s inherit_errexit

command=${1:?usage: bench-request.sh request|admit|preflight|report DIRECTORY [RUN ATTEMPT]}
work=${2:?usage: bench-request.sh request|admit|preflight|report DIRECTORY [RUN ATTEMPT]}
shift 2
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
repository=${GITHUB_REPOSITORY:?}
[[ "$repository" == buster14a/buster ]]
gh=${BENCH_GH:-gh}
remote=${BENCH_REMOTE:-https://github.com/buster14a/buster.git}
mkdir -p "$work"
work=$(cd "$work" && pwd)
tool=${BENCH_TOOL:-$work/bench}
if [ -z "${BENCH_TOOL:-}" ]; then
    cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing "$root/tools/ci/bench.c" -o "$tool"
fi

now() { printf '%s\n' "${BENCH_NOW:-$(date +%s)}"; }
number() { [[ "$1" =~ ^[1-9][0-9]*$ && ${#1} -le 16 ]]; }
sha() { [[ "$1" =~ ^[0-9a-f]{40}$ ]]; }
digest() { [[ "$1" =~ ^[0-9a-f]{64}$ ]]; }
hash() { sha256sum | cut -d' ' -f1; }
kv() { awk -F '\t' -v key="$2" '$1 == key { print $2 }' "$1"; }
out_value() { awk -F '=' -v key="$2" '$1 == key { print $2 }' "$1"; }
output() { printf '%s=%s\n' "$1" "$2" >> "${GITHUB_OUTPUT:-/dev/null}"; }
summary() { cat "$1" >> "${GITHUB_STEP_SUMMARY:-/dev/null}"; }
api() { timeout --kill-after=5s 45s "$gh" api "$@"; }
fail() { printf 'bench-request: %s\n' "$*" >&2; exit 1; }

revision_digest()
{
    awk -F '\t' '$1 ~ /^(head|head_tree|head_repository_id|base|base_tree|base_ref|base_repository_id)$/ {print}' "$1" | hash
}

# The only shell-executable inputs are pinned main files. Hash their Git objects
# (including external harness pins) rather than mutable working-tree contents.
recipe()
{
    git -C "$root" ls-tree -rz "$1" -- .github/workflows/9700x.yml tools/ci tools/performance tools/allcore/allcore.c \
        src/buster/compiler/profile.c src/buster/compiler/profile_order.h | hash
}
recipe_reader()
{
    local controller=$1 path
    for path in tools/ci/bench-run.c tools/ci/changes.c src/buster/compiler/profile_order.h; do
        mkdir -p "$work/reader/$(dirname "$path")"
        git -C "$root" show "$controller:$path" > "$work/reader/$path"
    done
    cc -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing "$work/reader/tools/ci/bench-run.c" -lm -o "$work/bench-run"
}
fetch_commit()
{
    sha "$1" || fail 'invalid commit'
    if ! git -C "$root" cat-file -e "$1^{commit}" 2>/dev/null; then
        GIT_TERMINAL_PROMPT=0 timeout --kill-after=5s 60s git -C "$root" \
            -c credential.helper= -c http.extraHeader= fetch --no-tags --no-recurse-submodules "$remote" "$1"
    fi
}

# Bound every API collection; an incomplete collection cannot authorize work.
pages()
{
    local endpoint=$1 destination=$2 page count
    : > "$destination.pages"
    for ((page=1; page<=20; page++)); do
        api "$endpoint?per_page=100&page=$page" > "$destination.page" || fail 'API collection unavailable'
        count=$(jq -er 'if type == "array" then length else error("not an array") end' "$destination.page") || fail 'invalid API collection'
        jq -c . "$destination.page" >> "$destination.pages" || fail 'invalid API page'
        if [ "$count" -lt 100 ]; then break; fi
    done
    [ "$count" -lt 100 ] || fail 'API collection exceeded 2,000 entries'
    jq -s 'add' "$destination.pages" > "$destination" || fail 'invalid collected pages'
    rm "$destination.pages" "$destination.page"
}
permission()
{
    local login=$1 result
    [[ "$login" =~ ^[A-Za-z0-9][A-Za-z0-9-]{0,38}$ ]] || { printf 'none\n'; return; }
    if result=$(api "repos/$repository/collaborators/$login/permission"); then
        jq -er '.permission | select(type == "string")' <<< "$result" || printf 'none\n'
    else
        # A missing/currently revoked collaborator is denied. API outages deny too.
        printf 'none\n'
    fi
}
reviews()
{
    local pr=$1 login perm
    pages "repos/$repository/pulls/$pr/reviews" "$work/reviews.json"
    jq -r '[.[] | select(.user.type == "User") | .user.login] | unique[]' "$work/reviews.json" > "$work/reviewer-logins" ||
        fail 'invalid reviewer identities'
    : > "$work/permissions.tsv"
    while IFS= read -r login; do
        perm=$(permission "$login")
        printf '%s\t%s\n' "$login" "$perm" >> "$work/permissions.tsv"
    done < "$work/reviewer-logins"
    jq -r --rawfile permissions "$work/permissions.tsv" '
        ($permissions | split("\n") | map(select(length > 0) | split("\t") | {key:.[0],value:.[1]}) | from_entries) as $p |
        .[] | select(.user.type == "User" and .submitted_at != null) |
        [.id,.user.id,.state,.commit_id,($p[.user.login] // "none"),(.submitted_at | fromdateiso8601),
         (.state == "COMMENTED" and .body == ("Reviewed for shared runner: " + .commit_id))] | @tsv
    ' "$work/reviews.json" > "$work/reviews.tsv" || fail 'invalid review data'
}

# One result comment per accepted request doubles as its durable receipt.
# Other users' comments never establish history or the right to write a result.
receipt_row()
{
    jq -er '
        select(.user.login == "github-actions[bot]" and .user.type == "Bot") |
        .body | split("\n") |
        map(select(startswith("<!-- buster-bench-v1\t") and endswith(" -->"))) |
        if length == 1 then .[0] | ltrimstr("<!-- buster-bench-v1\t") | rtrimstr(" -->")
        else empty end
    ' "$1"
}
history()
{
    local pr=$1 comment
    pages "repos/$repository/issues/$pr/comments" "$work/comments.json"
    jq -c '.[]' "$work/comments.json" > "$work/comments.lines" || fail 'invalid comments'
    : > "$work/history.tsv"
    while IFS= read -r comment; do
        printf '%s\n' "$comment" > "$work/comment-history.json"
        receipt_row "$work/comment-history.json" >> "$work/history.tsv" || true
    done < "$work/comments.lines"
}
history_row()
{
    local request=$1 status=$2
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s' \
        "$(kv "$request" key)" "$(kv "$request" pr)" "$(kv "$request" comment_id)" \
        "$(kv "$request" mode)" "$(kv "$request" requested_at)" "$status" \
        "$(kv "$request" head)" "$(kv "$request" base)" "$(kv "$request" selection)"
}
post_body()
{
    local pr=$1 body=$2 result=$3
    jq -n --rawfile body "$body" '{body:$body}' > "$work/comment-write.json"
    api -X POST "repos/$repository/issues/$pr/comments" --input "$work/comment-write.json" > "$result"
}
update_body()
{
    local receipt=$1 body=$2
    number "$receipt" || fail 'invalid result comment'
    jq -n --rawfile body "$body" '{body:$body}' > "$work/comment-write.json"
    api -X PATCH "repos/$repository/issues/comments/$receipt" --input "$work/comment-write.json" > /dev/null
}
footer()
{
    printf '\nAutomation: [bench-request.yml](https://github.com/%s/blob/%s/.github/workflows/bench-request.yml), request comment %s.\n' \
        "$repository" "$(kv "$1" controller)" "$(kv "$1" comment_id)"
}

# These are observations of the current PR, never its executable contents.
snapshot()
{
    local pr=$1 requester=$2 requested_at=$3 destination=$4
    api "repos/$repository/pulls/$pr" > "$work/pr.json" || fail 'PR unavailable'
    api "repos/$repository/issues/comments/$requester" > "$work/command.json" || fail 'command unavailable'
    jq -e --arg url "https://api.github.com/repos/$repository/issues/$pr" '
        .issue_url == $url and .user.type == "User" and .created_at == .updated_at
    ' "$work/command.json" > /dev/null || fail 'command was edited, removed, or belongs to another PR'
    local login perm head base
    login=$(jq -er '.user.login' "$work/command.json")
    perm=$(permission "$login")
    head=$(jq -er '.head.sha' "$work/pr.json")
    base=$(jq -er '.base.sha' "$work/pr.json")
    sha "$head" && sha "$base" || fail 'PR has invalid commits'
    api "repos/$repository/git/commits/$head" > "$work/head.json" || fail 'head commit unavailable'
    api "repos/$repository/git/commits/$base" > "$work/base.json" || fail 'base commit unavailable'
    jq -n -r --slurpfile pr "$work/pr.json" --slurpfile command "$work/command.json" \
        --slurpfile head "$work/head.json" --slurpfile base "$work/base.json" \
        --arg permission "$perm" --arg epoch "$requested_at" '
        $pr[0] as $p | $command[0] as $c |
        {repository_id:1421805693,pr:$p.number,comment_id:$c.id,requester_id:$c.user.id,
         requester_permission:$permission,author_id:$p.user.id,state:$p.state,draft:$p.draft,
         head_repository_id:($p.head.repo.id // 0),base_repository_id:($p.base.repo.id // 0),
         base_ref:$p.base.ref,head:$p.head.sha,head_tree:$head[0].tree.sha,base:$p.base.sha,
         base_tree:$base[0].tree.sha,requested_at:$epoch} |
        to_entries[] | [.key,(.value | tostring)] | @tsv
    ' > "$destination" || fail 'invalid PR snapshot'
    reviews "$pr"
}

# No on-demand work consumes the nightly reservation, including a block which
# would run into it. The native preflight repeats this after the runner hook
# takes the lock. A refusal needs a fresh explicit request after the window.
window()
{
    local hour minute
    minute=$(TZ=Europe/Madrid date -d "@$(now)" '+%H %M') || return 1
    read -r hour minute <<< "$minute"
    [[ "$hour" =~ ^[0-9]{2}$ && "$minute" =~ ^[0-9]{2}$ ]] || return 1
    minute=$((10#$hour * 60 + 10#$minute))
    [ "$minute" -lt 90 ] || [ "$minute" -ge 480 ]
}

# Untrusted comments must not take GitHub's replaceable per-PR pending slot.
# This hosted probe has no concurrency group. It pins the first observed
# revision; the serialized request job repeats all checks and freezes the selection.
probe()
{
    [ "$#" -eq 0 ] && [ "${GITHUB_EVENT_NAME:?}" = issue_comment ] || fail 'probe requires a comment event'
    [ "${GITHUB_RUN_ATTEMPT:?}" = 1 ] || fail 'reruns are not new requests'
    local event=${GITHUB_EVENT_PATH:?} pr comment epoch mode selector reason observed_at
    jq -e '.action == "created" and .repository.id == 1421805693 and
        .issue.pull_request != null and .comment.user.type == "User"' "$event" > /dev/null
    pr=$(jq -er '.issue.number' "$event")
    comment=$(jq -er '.comment.id' "$event")
    number "$pr" && number "$comment" || fail 'invalid comment'
    jq -jr '.comment.body' "$event" > "$work/body.txt"
    "$tool" command --body "$work/body.txt" --output "$work/command.outputs"
    case "$(out_value "$work/command.outputs" decision)" in
        ignore) output eligible false; exit 0 ;;
        reject)
            {
                printf 'Unrecognized benchmark command. Use exactly /bench, /bench NAME, /bench compare, or /bench full.\n\nKnown names:\n\n'
                "$tool" names | paste -sd ', ' -
                printf '\nSee docs/ci.md, “Requested PR benchmarks”.\n'
            } > "$work/rejected.md"
            post_body "$pr" "$work/rejected.md" "$work/rejected-comment.json"
            output eligible false
            summary "$work/rejected.md"
            exit 0 ;;
        command) ;;
        *) fail 'invalid command decision' ;;
    esac
    epoch=$(jq -er '.comment.created_at | fromdateiso8601' "$event")
    mode=$(out_value "$work/command.outputs" mode)
    selector=$(out_value "$work/command.outputs" selector)
    observed_at=$(now)
    snapshot "$pr" "$comment" "$epoch" "$work/probe.tsv"
    jq -jr '.body' "$work/command.json" > "$work/current-body.txt"
    cmp "$work/body.txt" "$work/current-body.txt" || fail 'command changed before probe'
    {
        printf 'controller\t%s\nrecipe\t%064d\ncorpus\t%064d\nselection\t%064d\nkey\t%064d\nmode\t%s\nselector\t%s\n' \
            "${GITHUB_SHA:?}" 0 0 0 0 "$mode" "$selector"
    } >> "$work/probe.tsv"
    : > "$work/empty-history.tsv"
    "$tool" admit --facts "$work/probe.tsv" --reviews "$work/reviews.tsv" --history "$work/empty-history.tsv" \
        --now "$(now)" --output "$work/decision.outputs"
    if [ "$(out_value "$work/decision.outputs" admitted)" = true ] && window; then
        output revision_pin "$observed_at:$(revision_digest "$work/probe.tsv")"
        output eligible true
    else
        reason=$(out_value "$work/decision.outputs" reason)
        if ! window; then reason=nightly-reservation; fi
        {
            printf 'Benchmark request not admitted: %s.\n\n' "$reason"
            printf 'A current repository writer and a review of this exact head are required. Review before requesting; an authorized /bench comment alone does not establish code trust.\n\n'
            printf 'The 02:00–08:00 Europe/Madrid nightly reservation includes a 30-minute guard. Commands, permissions, review attestation and recovery: docs/ci.md, “Requested PR benchmarks”.\n'
            footer "$work/probe.tsv"
        } > "$work/rejected.md"
        post_body "$pr" "$work/rejected.md" "$work/rejected-comment.json"
        output eligible false
        summary "$work/rejected.md"
    fi
}

request()
{
    [ "$#" -eq 0 ] || fail 'request has unexpected arguments'
    [ "${GITHUB_EVENT_NAME:?}" = issue_comment ] || fail 'not an issue comment'
    [ "${GITHUB_RUN_ATTEMPT:?}" = 1 ] || fail 'reruns do not authorize another measurement'
    local event=${GITHUB_EVENT_PATH:?} pr comment controller epoch mode selector key receipt observed_at pinned_revision
    local revision_pin=${BENCH_PROBE_PIN:-}
    jq -e '.action == "created" and .repository.id == 1421805693 and
        .issue.pull_request != null and .comment.user.type == "User"' "$event" > /dev/null
    pr=$(jq -er '.issue.number' "$event")
    comment=$(jq -er '.comment.id' "$event")
    number "$pr" && number "$comment" || fail 'invalid issue or comment'
    jq -jr '.comment.body' "$event" > "$work/body.txt"
    "$tool" command --body "$work/body.txt" --output "$work/command.outputs"
    case "$(out_value "$work/command.outputs" decision)" in
      ignore) exit 0 ;;
      reject)
        printf 'Unrecognized benchmark command. Use exactly /bench, /bench NAME, /bench compare, or /bench full; see docs/ci.md.\n' > "$work/rejected.md"
        "$tool" names >> "$work/rejected.md"
        post_body "$pr" "$work/rejected.md" "$work/rejected-comment.json"
        summary "$work/rejected.md"
        exit 0 ;;
      command) ;;
      *) fail 'invalid parser decision' ;;
    esac
    mode=$(out_value "$work/command.outputs" mode)
    selector=$(out_value "$work/command.outputs" selector)
    [ -n "$selector" ] || selector=-
    epoch=$(jq -er '.comment.created_at | fromdateiso8601' "$event")
    controller=${GITHUB_SHA:?}
    sha "$controller" && [ "$(git -C "$root" rev-parse HEAD)" = "$controller" ] || fail 'unmatched controller checkout'
    observed_at=${revision_pin%%:*}
    pinned_revision=${revision_pin#*:}
    number "$observed_at" && digest "$pinned_revision" || fail 'missing or malformed probe revision'
    snapshot "$pr" "$comment" "$epoch" "$work/facts.tsv"
    jq -jr '.body' "$work/command.json" > "$work/current-body.txt"
    cmp "$work/body.txt" "$work/current-body.txt" || fail 'comment changed before resolution'
    if [ "$pinned_revision" != "$(revision_digest "$work/facts.tsv")" ]; then
        printf 'Benchmark request became stale before admission. The PR head or base changed after the command was checked. Review the current head and post a fresh command.\n' > "$work/rejected.md"
        post_body "$pr" "$work/rejected.md" "$work/rejected-comment.json"
        summary "$work/rejected.md"
        exit 0
    fi
    # Do no Git/object or path-selection work for unauthorized requests.
    case "$(kv "$work/facts.tsv" requester_permission)" in
        write|maintain|admin) ;;
        *) printf 'Benchmark request denied: current repository write permission is required.\n' > "$work/rejected.md"
           post_body "$pr" "$work/rejected.md" "$work/rejected-comment.json"; summary "$work/rejected.md"; exit 0 ;;
    esac
    local head base path
    head=$(kv "$work/facts.tsv" head)
    base=$(kv "$work/facts.tsv" base)
    fetch_commit "$head"
    fetch_commit "$base"
    : > "$work/files.txt"
    git -C "$root" diff --no-renames --name-only -z "$base...$head" > "$work/files.nul"
    while IFS= read -r -d '' path; do
        [[ "$path" != *$'\n'* && "$path" != *$'\r'* && "$path" != *$'\t'* && ${#path} -le 4096 ]] || fail 'unsupported changed path'
        printf '%s\n' "$path" >> "$work/files.txt"
    done < "$work/files.nul"
    [ "$(stat -c %s "$work/files.txt")" -le 262144 ] || fail 'too many changed paths'
    git -C "$root" show "$base:.github/workflows/9700x.yml" > "$work/base-workflow.yml"
    git -C "$root" show "$head:.github/workflows/9700x.yml" > "$work/head-workflow.yml"
    local select_args=(select --mode "$mode" --files "$work/files.txt" --base-workflow "$work/base-workflow.yml"
        --workflow "$work/head-workflow.yml" --root "$root" --output "$work/selection.txt")
    if [ "$mode" = named ]; then select_args+=(--selector "$selector"); fi
    "$tool" "${select_args[@]}"
    {
        printf 'controller\t%s\nrecipe\t%s\ncorpus\t%s\nselection\t%s\nmode\t%s\nselector\t%s\n' \
            "$controller" "$(recipe "$controller")" \
            391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd \
            "$(hash < "$work/selection.txt")" "$mode" "$selector"
    } >> "$work/facts.tsv"
    # A request's identity excludes the caller and time: equivalent authorized
    # commands deduplicate while pending. Every receipt still keeps its comment.
    key=$(awk -F '\t' '$1 !~ /^(comment_id|requester_id|requester_permission|requested_at|state|draft|author_id)$/ {print}' \
        "$work/facts.tsv" | LC_ALL=C sort | hash)
    printf 'key\t%s\n' "$key" >> "$work/facts.tsv"
    history "$pr"
    "$tool" admit --facts "$work/facts.tsv" --reviews "$work/reviews.tsv" --history "$work/history.tsv" \
        --now "$(now)" --output "$work/decision.outputs"
    if [ "$(out_value "$work/decision.outputs" admitted)" != true ] || ! window; then
        {
            printf 'Benchmark request not admitted: %s.\n' "$(out_value "$work/decision.outputs" reason)"
            if ! window; then printf 'The 02:00–08:00 Europe/Madrid nightly reservation (plus a 30-minute guard) is protected; request again after 08:00.\n'; fi
            printf '\nCommands, review requirements and limits: docs/ci.md, “Requested PR benchmarks”.\n'
            footer "$work/facts.tsv"
        } > "$work/rejected.md"
        post_body "$pr" "$work/rejected.md" "$work/rejected-comment.json"
        summary "$work/rejected.md"
        exit 0
    fi
    # Revalidate after collection, before recording the immutable request.
    snapshot "$pr" "$comment" "$epoch" "$work/current.tsv"
    for field in controller recipe corpus selection mode selector key; do
        printf '%s\t%s\n' "$field" "$(kv "$work/facts.tsv" "$field")" >> "$work/current.tsv"
    done
    "$tool" current --request "$work/facts.tsv" --facts "$work/current.tsv" --reviews "$work/reviews.tsv" \
        --now "$(now)" --output "$work/current.outputs"
    [ "$(out_value "$work/current.outputs" admitted)" = true ] || fail 'PR changed during admission'
    mkdir "$work/request"
    cp "$work/facts.tsv" "$work/request/request.tsv"
    cp "$work/selection.txt" "$work/files.txt" "$work/request/"
    {
        printf '### Requested PR benchmarks\n\nAccepted %s for head %s (tree %s), against base %s (tree %s).\n\n' \
            "$mode" "$head" "$(kv "$work/facts.tsv" head_tree)" "$base" "$(kv "$work/facts.tsv" base_tree)"
        printf 'The measured candidate is the PR head, not a prospective merge. The request was resolved at %s UTC; later pushes do not replace these revisions.\n\n' \
            "$(date -u -d "@$observed_at" '+%Y-%m-%d %H:%M:%S')"
        printf '[Request run](https://github.com/%s/actions/runs/%s). Waiting for independent native admission; no performance verdict yet.\n' "$repository" "$GITHUB_RUN_ID"
        footer "$work/facts.tsv"
        printf '\n<!-- buster-bench-v1\t%s -->\n' "$(history_row "$work/facts.tsv" pending)"
    } > "$work/accepted.md"
    post_body "$pr" "$work/accepted.md" "$work/receipt.json"
    receipt=$(jq -er '.id' "$work/receipt.json")
    number "$receipt" || fail 'no result comment identity'
    {
        printf 'version\t1\ndispatcher_run\t%s\ndispatcher_attempt\t1\nreceipt\t%s\nresolved_at\t%s\n' "$GITHUB_RUN_ID" "$receipt" "$observed_at"
        printf 'request_sha256\t%s\nfiles_sha256\t%s\n' "$(hash < "$work/request/request.tsv")" "$(hash < "$work/request/files.txt")"
    } > "$work/request/origin.tsv"
    output accepted true
    output key "$key"
    output pr "$pr"
    summary "$work/accepted.md"
}

# Extract bounded data members, never archive paths. Extra/duplicate members
# fail, including a symlink or traversal name that an extractor might follow.
request_archive()
{
    local run=$1 attempt=$2 destination=$3 listing id size member limit
    local -a zip_names zip_read
    # Benchpress has bsdtar, as used by the native bundle transport. Hosted
    # jobs can also use unzip. Stream only the fixed member names below.
    if command -v bsdtar > /dev/null; then
        zip_names=(bsdtar -tf "$work/request.zip")
        zip_read=(bsdtar -xOf "$work/request.zip")
    elif command -v unzip > /dev/null; then
        zip_names=(unzip -Z1 "$work/request.zip")
        zip_read=(unzip -p "$work/request.zip")
    else
        fail 'bsdtar or unzip is required for the request archive'
    fi
    mkdir -p "$destination"
    listing=$(api "repos/$repository/actions/runs/$run/artifacts?name=bench-request-$run-$attempt&per_page=100")
    id=$(jq -er --arg name "bench-request-$run-$attempt" --argjson run "$run" '
        [.artifacts[] | select(.name == $name and .expired == false and .workflow_run.id == $run)] |
        if length == 1 and .[0].size_in_bytes <= 524288 then .[0].id else error("missing or ambiguous request") end
    ' <<< "$listing")
    number "$id" || fail 'invalid artifact ID'
    api "repos/$repository/actions/artifacts/$id/zip" > "$work/request.zip"
    [ "$(stat -c %s "$work/request.zip")" -le 524288 ] || fail 'oversized archive'
    printf '%s\n' files.txt origin.tsv request.tsv selection.txt > "$work/expected-members"
    "${zip_names[@]}" | LC_ALL=C sort > "$work/members"
    cmp "$work/members" "$work/expected-members" || fail 'unexpected archive members'
    for member in files.txt origin.tsv request.tsv selection.txt; do
        limit=16384
        if [ "$member" = files.txt ]; then limit=262144; fi
        "${zip_read[@]}" "$member" | head -c "$((limit + 1))" > "$destination/$member"
        size=$(stat -c %s "$destination/$member")
        [ "$size" -le "$limit" ] || fail 'oversized request member'
    done
}
source_request()
{
    local run=$1 attempt=$2 destination=$3 live=${4:-live} workflow_id source_controller field expected member
    number "$run" && [ "$attempt" = 1 ] || fail 'only an original request attempt is valid'
    api "repos/$repository/actions/runs/$run/attempts/$attempt" > "$work/source-run.json"
    workflow_id=$(api "repos/$repository/actions/workflows/bench-request.yml" | jq -er '.id')
    number "$workflow_id" || fail 'missing dispatcher workflow'
    jq -e --argjson run "$run" --argjson workflow "$workflow_id" '
        .id == $run and .run_attempt == 1 and .workflow_id == $workflow and
        .path == ".github/workflows/bench-request.yml" and .event == "issue_comment" and
        .head_repository.id == 1421805693 and .repository.id == 1421805693 and
        .head_branch == "main" and .status == "completed" and .conclusion == "success"
    ' "$work/source-run.json" > /dev/null || fail 'untrusted dispatcher provenance'
    source_controller=$(jq -er '.head_sha' "$work/source-run.json")
    sha "$source_controller" || fail 'invalid dispatcher revision'
    fetch_commit "$source_controller"
    # A branch with a spoofed name is insufficient: control code belongs to main.
    GIT_TERMINAL_PROMPT=0 timeout --kill-after=5s 60s git -C "$root" -c credential.helper= \
        -c http.extraHeader= fetch --no-tags --no-recurse-submodules "$remote" main
    git -C "$root" merge-base --is-ancestor "$source_controller" FETCH_HEAD || fail 'controller is not on main'
    request_archive "$run" "$attempt" "$destination"
    # Reject duplicate, unknown and malformed origin fields before using any.
    printf '%s\n' dispatcher_attempt dispatcher_run files_sha256 receipt request_sha256 resolved_at version > "$work/origin-fields"
    cut -f1 "$destination/origin.tsv" | LC_ALL=C sort > "$work/origin-actual"
    cmp "$work/origin-fields" "$work/origin-actual" || fail 'invalid origin schema'
    awk -F '\t' 'NF != 2 {exit 1}' "$destination/origin.tsv" || fail 'invalid origin record'
    [ "$(kv "$destination/origin.tsv" version)" = 1 ] &&
        [ "$(kv "$destination/origin.tsv" dispatcher_run)" = "$run" ] &&
        [ "$(kv "$destination/origin.tsv" dispatcher_attempt)" = "$attempt" ] || fail 'origin does not match dispatcher'
    number "$(kv "$destination/origin.tsv" receipt)" &&
        number "$(kv "$destination/origin.tsv" resolved_at)" || fail 'invalid receipt or resolution time'
    for field in request files; do
        expected=$(kv "$destination/origin.tsv" "${field}_sha256")
        digest "$expected" || fail 'invalid data digest'
        if [ "$field" = request ]; then member=request.tsv; else member=files.txt; fi
        [ "$(hash < "$destination/$member")" = "$expected" ] || fail 'request data digest mismatch'
    done
    # Validate the entire strict manifest even when a historical report no
    # longer has a live command or approval. A policy rejection is data; malformed
    # fields still exit 2 and abort the consumer.
    "$tool" current --request "$destination/request.tsv" --facts "$destination/request.tsv" \
        --reviews /dev/null --now "$(now)" --output "$work/schema.outputs"
    local request=$destination/request.tsv pr comment requested_at login
    pr=$(kv "$request" pr)
    comment=$(kv "$request" comment_id)
    requested_at=$(kv "$request" requested_at)
    number "$pr" && number "$comment" && number "$requested_at" || fail 'invalid request identity'
    [ "$(kv "$request" controller)" = "$source_controller" ] || fail 'controller mismatch'
    [ "$(kv "$request" recipe)" = "$(recipe "$source_controller")" ] || fail 'recipe mismatch'
    [ "$(kv "$request" corpus)" = 391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd ] || fail 'corpus mismatch'
    [ "$(kv "$request" selection)" = "$(hash < "$destination/selection.txt")" ] || fail 'selection mismatch'
    local key
    key=$(awk -F '\t' '$1 !~ /^(comment_id|requester_id|requester_permission|requested_at|state|draft|author_id|key)$/ {print}' \
        "$request" | LC_ALL=C sort | hash)
    [ "$(kv "$request" key)" = "$key" ] || fail 'request identity mismatch'
    jq -e --argjson actor "$(kv "$request" requester_id)" --argjson epoch "$requested_at" '
        .actor.id == $actor and (.created_at | fromdateiso8601) >= $epoch and
        (.created_at | fromdateiso8601) <= $epoch + 7200
    ' "$work/source-run.json" > /dev/null || fail 'command is not bound to dispatcher actor/time'
    if [ "$live" = live ]; then
        api "repos/$repository/issues/comments/$comment" > "$work/bound-command.json"
        jq -e --arg url "https://api.github.com/repos/$repository/issues/$pr" \
            --argjson id "$comment" --argjson actor "$(kv "$request" requester_id)" --argjson epoch "$requested_at" '
            .id == $id and .issue_url == $url and .user.id == $actor and
            (.created_at | fromdateiso8601) == $epoch and .created_at == .updated_at
        ' "$work/bound-command.json" > /dev/null || fail 'request comment binding changed'
        jq -jr '.body' "$work/bound-command.json" > "$work/bound-body.txt"
        "$tool" command --body "$work/bound-body.txt" --output "$work/bound-command.outputs"
        [ "$(out_value "$work/bound-command.outputs" decision)" = command ] &&
            [ "$(out_value "$work/bound-command.outputs" mode)" = "$(kv "$request" mode)" ] &&
            [ "$(out_value "$work/bound-command.outputs" selector)" = "$(kv "$request" selector)" ] || fail 'request command mismatch'
    elif [ "$live" != historical ]; then fail 'invalid source read mode'; fi
    api "repos/$repository/issues/comments/$(kv "$destination/origin.tsv" receipt)" > "$work/receipt.json"
    jq -e --arg url "https://api.github.com/repos/$repository/issues/$pr" '.issue_url == $url' "$work/receipt.json" > /dev/null
    receipt_row "$work/receipt.json" > "$work/receipt-row.tsv"
    # State is mutable; all remaining receipt columns are the immutable request.
    history_row "$request" pending | awk -F '\t' 'BEGIN {OFS="\t"} {$6="-"; print}' > "$work/expected-receipt.tsv"
    awk -F '\t' 'BEGIN {OFS="\t"} {$6="-"; print}' "$work/receipt-row.tsv" > "$work/actual-receipt.tsv"
    cmp "$work/expected-receipt.tsv" "$work/actual-receipt.tsv" || fail 'result comment identity mismatch'
}

current_request()
{
    local request=$1 field
    snapshot "$(kv "$request" pr)" "$(kv "$request" comment_id)" "$(kv "$request" requested_at)" "$work/current.tsv"
    for field in controller recipe corpus selection mode selector key; do
        printf '%s\t%s\n' "$field" "$(kv "$request" "$field")" >> "$work/current.tsv"
    done
    "$tool" current --request "$request" --facts "$work/current.tsv" --reviews "$work/reviews.tsv" \
        --now "$(now)" --output "$work/current.outputs" || fail 'invalid current request'
    [ "$(out_value "$work/current.outputs" admitted)" = true ]
}
superseded()
{
    local request=$1 epoch comment
    history "$(kv "$request" pr)"
    epoch=$(kv "$request" requested_at)
    comment=$(kv "$request" comment_id)
    # IDs break ties between two comments in the same second.
    awk -F '\t' -v epoch="$epoch" -v comment="$comment" '
        $5 > epoch || ($5 == epoch && $3 > comment) {newer=1}
        END {exit newer ? 0 : 1}
    ' "$work/history.tsv"
}
worker_binding()
{
    jq -er '.body | split("\n") | map(select(startswith("<!-- buster-bench-worker\t") and endswith(" -->"))) |
        if length == 1 then .[0] | ltrimstr("<!-- buster-bench-worker\t") | rtrimstr(" -->")
        elif length == 0 then "" else error("duplicate worker binding") end' "$work/receipt.json"
}
admit()
{
    [ "$#" -eq 2 ] || fail 'admission requires dispatcher run and attempt'
    source_request "$1" "$2" "$work/request"
    local request=$work/request/request.tsv pr controller
    pr=$(kv "$request" pr)
    controller=$(kv "$request" controller)
    output pr "$pr"
    output controller "$controller"
    output key "$(kv "$request" key)"
    if ! current_request "$request" || superseded "$request" || ! window; then
        output admitted false
        printf 'Request refused before native execution: stale, untrusted, superseded, expired, or inside the nightly reservation.\n' > "$work/refused.md"
        summary "$work/refused.md"
        exit 0
    fi
    [ "$(git -C "$root" rev-parse HEAD)" = "$controller" ] || fail 'admission must use pinned control checkout'
    recipe_reader "$controller"
    "$work/bench-run" plan --mode "$(kv "$request" mode)" --selection "$work/request/selection.txt" \
        --workflow "$root/.github/workflows/9700x.yml" --directory "$work/plan" > "$work/matrix.json"
    output matrix "$(cat "$work/matrix.json")"
    if [ "$(jq -er '.include | length' "$work/matrix.json")" = 0 ]; then
        output admitted false
        printf 'No benchmark recipes are selected by these changed paths; no native job is admitted. Performance is unmeasured.\n' > "$work/unmeasured.md"
        summary "$work/unmeasured.md"
    else
        output admitted true
        local head base checker=false bundle=false
        head=$(kv "$request" head)
        base=$(kv "$request" base)
        if [ "$(kv "$request" mode)" = compare ] && grep -q $'\tchecker$' "$work/plan/blocks.tsv"; then checker=true; fi
        if [ "${BUSTER_ZEN5_BUNDLES:-}" = on ]; then
            # Keep older reviewed revisions measurable using their supported build contract.
            fetch_commit "$head"
            fetch_commit "$base"
            if git -C "$root" show "$head:build.sh" | grep BUSTER_SYSROOT > /dev/null &&
               git -C "$root" show "$base:build.sh" | grep BUSTER_SYSROOT > /dev/null; then
                bundle=true
            fi
        fi
        output head "$head"
        output base "$base"
        output checker "$checker"
        output bundle "$bundle"
    fi
}

# This hosted job shares the dispatcher's per-PR concurrency group. It binds
# exactly one worker to the receipt; redelivery and workflow reruns cannot
# authorize a second native campaign. Only this hosted job can cancel older
# optional workers; the native token cannot cancel, dispatch or comment.
claim()
{
    [ "$#" -eq 2 ] && [ "${GITHUB_RUN_ATTEMPT:?}" = 1 ] || fail 'claim requires an original worker attempt'
    source_request "$1" "$2" "$work/request"
    local request=$work/request/request.tsv bound worker comment old_source worker_workflow
    local old_key old_pr old_comment old_mode old_epoch old_state old_head old_base old_selection
    number "${GITHUB_RUN_ID:?}" || fail 'invalid worker run'
    bound=$(worker_binding)
    if [ -n "$bound" ] && [ "$bound" != "$GITHUB_RUN_ID" ]; then
        output admitted false
        exit 0
    fi
    if ! current_request "$request" || superseded "$request" || ! window; then
        output admitted false
        exit 0
    fi
    worker_workflow=$(api "repos/$repository/actions/workflows/bench-run.yml" | jq -er '.id')
    number "$worker_workflow" || fail 'missing worker identity'
    # Read older receipts while holding the same short hosted admission group.
    while IFS= read -r comment; do
        printf '%s\n' "$comment" > "$work/older-receipt.json"
        local row
        row=$(receipt_row "$work/older-receipt.json") || continue
        IFS=$'\t' read -r old_key old_pr old_comment old_mode old_epoch old_state old_head old_base old_selection <<< "$row"
        [ "$old_pr" = "$(kv "$request" pr)" ] && [ "$old_comment" != "$(kv "$request" comment_id)" ] || continue
        case "$old_state" in pending|running) ;; *) continue ;; esac
        worker=$(jq -r '.body | split("\n")[] | select(startswith("<!-- buster-bench-worker\t") and endswith(" -->")) |
            ltrimstr("<!-- buster-bench-worker\t") | rtrimstr(" -->")' "$work/older-receipt.json")
        number "$worker" || continue
        [ "$worker" != "$GITHUB_RUN_ID" ] || continue
        api "repos/$repository/actions/runs/$worker" > "$work/older-worker.json"
        jq -e --argjson id "$worker" --argjson workflow "$worker_workflow" '
            .id == $id and .workflow_id == $workflow and .run_attempt == 1 and
            .path == ".github/workflows/bench-run.yml" and .event == "workflow_run" and .head_branch == "main" and
            .repository.id == 1421805693 and .head_repository.id == 1421805693 and .status != "completed" and
            (.display_title | test("^Bench request [1-9][0-9]{0,15}$"))
        ' "$work/older-worker.json" > /dev/null || continue
        old_source=$(jq -er '.display_title | ltrimstr("Bench request ")' "$work/older-worker.json")
        # Authenticate the old worker's own request, PR and receipt as well as
        # its workflow. A malformed receipt cannot cancel another PR's worker.
        local old_work=$work/older-$worker
        if ! bash "$root/tools/ci/bench-request.sh" source-report "$old_work" "$old_source" 1; then continue; fi
        [ "$(kv "$old_work/request/request.tsv" pr)" = "$old_pr" ] &&
            [ "$(kv "$old_work/request/request.tsv" comment_id)" = "$old_comment" ] &&
            [ "$(kv "$old_work/request/request.tsv" key)" = "$old_key" ] &&
            [ "$(kv "$old_work/request/origin.tsv" receipt)" = "$(jq -er '.id' "$work/older-receipt.json")" ] || continue
        [ "$(jq -r '.body | split("\n")[] | select(startswith("<!-- buster-bench-worker\t") and endswith(" -->")) |
            ltrimstr("<!-- buster-bench-worker\t") | rtrimstr(" -->")' "$old_work/receipt.json")" = "$worker" ] || continue
        # Only the optional worker bound above may be cancelled, never nightly
        # or correctness runs, and a completed run needs no cancellation.
        api -X POST "repos/$repository/actions/runs/$worker/cancel" > /dev/null || true
    done < <(jq -c '.[]' "$work/comments.json")
    jq -r '.body' "$work/receipt.json" | sed '/^<!-- buster-bench-v1/d; /^<!-- buster-bench-worker/d' > "$work/claimed.md"
    {
        printf '\n[Measurement run](https://github.com/%s/actions/runs/%s). Native blocks remain subject to a fresh trust and window check.\n' "$repository" "$GITHUB_RUN_ID"
        printf '\n<!-- buster-bench-v1\t%s -->\n' "$(history_row "$request" running)"
        printf '<!-- buster-bench-worker\t%s -->\n' "$GITHUB_RUN_ID"
    } >> "$work/claimed.md"
    update_body "$(kv "$work/request/origin.tsv" receipt)" "$work/claimed.md"
    output admitted true
}
preflight()
{
    [ "$#" -eq 2 ] && [ "${GITHUB_RUN_ATTEMPT:?}" = 1 ] || fail 'preflight requires an original worker attempt'
    source_request "$1" "$2" "$work/request"
    [ "$(worker_binding)" = "${GITHUB_RUN_ID:?}" ] || fail 'this worker does not own the request'
    current_request "$work/request/request.tsv" || fail 'request no longer trusted or current'
    ! superseded "$work/request/request.tsv" || fail 'request superseded'
    window || fail 'nightly reservation is closed to optional measurements'
}

# The result archive is read as data. The hosted writer never renders a
# candidate-supplied Markdown document or executes a retained reproduction.
result_record()
{
    local id=$1 destination=$2
    number "$id" || fail 'invalid result artifact ID'
    api "repos/$repository/actions/artifacts/$id/zip" > "$work/result.zip" || return 1
    [ "$(stat -c %s "$work/result.zip")" -le 33554432 ] || fail 'oversized result archive'
    [ "$(unzip -Z1 "$work/result.zip" | awk '$0 == "record.json" {n++} END {print n+0}')" = 1 ] || fail 'missing or duplicate result record'
    unzip -p "$work/result.zip" record.json | head -c 1048577 > "$destination" || return 1
    [ "$(stat -c %s "$destination")" -le 1048576 ] || fail 'oversized result record'
}
valid_result()
{
    local file=$1 request=$2 group=$3
    jq -e --arg key "$(kv "$request" key)" --arg group "$group" \
        --argjson pr "$(kv "$request" pr)" --arg head "$(kv "$request" head)" \
        --arg head_tree "$(kv "$request" head_tree)" --arg base "$(kv "$request" base)" \
        --arg base_tree "$(kv "$request" base_tree)" --arg controller "$(kv "$request" controller)" \
        --arg recipe "$(kv "$request" recipe)" --arg corpus "$(kv "$request" corpus)" \
        --arg selection "$(kv "$request" selection)" --arg mode "$(kv "$request" mode)" '
        def hex($n): type == "string" and test("^[0-9a-f]{" + ($n|tostring) + "}$");
        def number_value: type == "number" and isfinite and . >= 0 and . < 1e15;
        def sample: type == "object" and (.samples | type == "number") and
            .samples >= 1 and .samples <= 64 and .samples == (.samples | floor) and
            (.median | number_value) and (.min | number_value) and (.max | number_value) and
            .min > 0 and .min <= .median and .median <= .max;
        .version == 1 and .key == $key and .pr == $pr and .group == $group and
        .head == $head and .head_tree == $head_tree and .base == $base and .base_tree == $base_tree and
        .controller == $controller and (.control_tree | hex(40)) and .recipe == $recipe and
        .corpus == $corpus and .selection == $selection and .mode == $mode and
        ((has("bundle_runtime_sha256") | not) or (.bundle_runtime_sha256 | . == "" or hex(64))) and
        (.status == "complete" or .status == "invalid_incomplete") and
        (.exit_status | type == "number") and .exit_status >= 0 and .exit_status <= 255 and .exit_status == (.exit_status | floor) and
        (.metrics | type == "array") and (.metrics | length) <= 64 and
        all(.metrics[];
            (.group | type == "string" and test("^[a-z0-9_-]{1,64}$")) and
            (.status == "invalid_incomplete" or
              (.status == "complete" and .metric == "complete recipe wall time" and .unit == "ms" and
               .direction == "lower is better" and .verdict == "descriptive_only" and
               (.values.head | sample) and .values.head.samples == (if $mode == "full" then 1 else 3 end) and
               .timing_path == (.group + "/timing.txt") and (.timing_sha256 | hex(64)) and
               (.timing_bytes | type == "number") and .timing_bytes > 0 and .timing_bytes <= 1048576 and
               .timing_bytes == (.timing_bytes | floor) and
               (if $mode == "compare" then
                 (.values.main | sample) and (.values["main-again"] | sample) and
                 .values.main.samples == .values.head.samples and .values["main-again"].samples == .values.head.samples and
                 (.delta_percent | type == "number" and isfinite and . > -100 and . < 1e12) and
                 (.control_delta_percent | type == "number" and isfinite and . > -100 and . < 1e12)
                else true end)))) and
        (if .status == "complete" then .exit_status == 0 and (.metrics | length) > 0 and
             all(.metrics[]; .status == "complete") else true end)
    ' "$file" > /dev/null
}
replay_result()
{
    local record=$1 mode=$2 group member expected bytes rounds=3
    [ "$mode" != full ] || rounds=1
    while IFS= read -r group; do
        member="$group/timing.txt"
        [ "$(unzip -Z1 "$work/result.zip" | awk -v member="$member" '$0 == member {n++} END {print n+0}')" = 1 ] || return 1
        unzip -p "$work/result.zip" "$member" | head -c 1048577 > "$work/timing.txt" || return 1
        expected=$(jq -er --arg group "$group" '.metrics[] | select(.group == $group) | .timing_sha256' "$record") || return 1
        bytes=$(jq -er --arg group "$group" '.metrics[] | select(.group == $group) | .timing_bytes' "$record") || return 1
        [ "$(stat -c %s "$work/timing.txt")" = "$bytes" ] &&
            [ "$(hash < "$work/timing.txt")" = "$expected" ] || return 1
        "$work/bench-run" report --mode "$mode" --timing "$work/timing.txt" --rounds "$rounds" > "$work/replayed.json" || return 1
        # Replay with the pinned reader verifies ordering, warmups, matching
        # samples and status, and recomputes every absolute value and delta.
        local projection='{status,metric,unit,direction,verdict,values,delta_percent,control_delta_percent,limitations}'
        jq -S "$projection" "$work/replayed.json" > "$work/replayed-values.json" || return 1
        jq -S --arg group "$group" ".metrics[] | select(.group == \$group) | $projection" "$record" > "$work/claimed-values.json" || return 1
        jq -e --slurpfile replay "$work/replayed-values.json" '. == $replay[0]' "$work/claimed-values.json" > /dev/null || return 1
    done < <(jq -r '.metrics[] | select(.status == "complete") | .group' "$record")
}
# Read only bounded evidence members below the expected artifact directory.
# Extract by member name to a new regular file, never using archive metadata.
replay_extract()
{
    local prefix=$1 destination=$2 member relative size total=0 count=0
    unzip -Z1 "$work/result.zip" > "$destination.entries" || return 1
    while IFS= read -r member; do
        case "$member" in "$prefix/"|"$prefix/"*/) continue ;; "$prefix/"*) ;; *) continue ;; esac
        relative=${member#"$prefix/"}
        [[ "$relative" =~ ^[a-zA-Z0-9._-]+(/[a-zA-Z0-9._-]+){0,2}$ && "/$relative/" != */../* && "/$relative/" != */./* ]] || return 1
        [ ! -e "$destination/input/$relative" ] || return 1
        count=$((count + 1))
        [ "$count" -le 400 ] || return 1
        mkdir -p "$destination/input/$(dirname "$relative")" || return 1
        unzip -p "$work/result.zip" "$member" | head -c 8388609 > "$destination/input/$relative" || return 1
        size=$(stat -c %s "$destination/input/$relative") || return 1
        total=$((total + size))
        [ "$size" -le 8388608 ] && [ "$total" -le 67108864 ] || return 1
    done < "$destination.entries"
    [ "$count" -gt 0 ]
}

replay_program_quality()
{
    local request=$1 destination=$2 controller
    controller=$(kv "$request" controller)
    replay_extract program-quality "$destination" || return 1
    mkdir -p "$destination/controller" || return 1
    git -C "$root" archive "$controller" tools/ci/program-quality.sh tools/performance \
        src/buster/compiler/profile_order.h docs/performance/buster-manifest-v1.schema.json |
        tar -x -C "$destination/controller" || return 1
    local status=0
    PROGRAM_QUALITY_INPUT="$destination/input" PROGRAM_QUALITY_BASE="$(kv "$request" base)" \
        GITHUB_SHA="$(kv "$request" head)" PROGRAM_QUALITY_REQUESTED=true PROGRAM_QUALITY_ADMITTED=true \
        PROGRAM_QUALITY_PROFILE=targeted RUNNER_TEMP="$destination" GITHUB_STEP_SUMMARY= \
        bash "$destination/controller/tools/ci/program-quality.sh" report || status=$?
    [ "$status" -le 1 ] || return 1
    jq -er '
        select(.portfolio == "generated-programs-v1" and .profile == "targeted" and .expected_cases == 5 and
            (.completed_cases | type == "number" and . >= 0 and . <= 5 and floor == .) and
            (.verdict == "pass" or .verdict == "regression" or .verdict == "inconclusive" or .verdict == "invalid_incomplete" or .verdict == "not_measured")) |
        "Generated-program portfolio `generated-programs-v1` (targeted): **\(.verdict)**, \(.completed_cases)/5 cases complete."
    ' "$destination/program-quality-verdict.json"
}

replay_compiler_portfolio()
{
    local request=$1 destination=$2 controller
    controller=$(kv "$request" controller)
    replay_extract compiler-portfolio "$destination" || return 1
    mkdir -p "$destination/controller" || return 1
    git -C "$root" archive "$controller" tools/ci/compiler-portfolio-{run,profile}.sh tools/performance \
        src/buster/compiler/profile_order.h docs/performance/buster-manifest-v1.schema.json |
        tar -x -C "$destination/controller" || return 1
    cc -std=c17 -D_GNU_SOURCE -O2 -Wall -Wextra -Werror "$destination/controller/tools/performance/paired.c" -lm \
        -o "$destination/paired" || return 1
    bash "$destination/controller/tools/ci/compiler-portfolio-profile.sh" replay targeted 1 \
        "$(kv "$request" base)" "$(kv "$request" head)" "$destination/input" "$destination/paired" \
        > "$destination/verdicts.jsonl" || return 1
    bash "$destination/controller/tools/ci/compiler-portfolio-profile.sh" summary "$destination/verdicts.jsonl"
}

report()
{
    [ "$#" -eq 2 ] || fail 'report requires worker run and attempt'
    local run=$1 attempt=$2 workflow_id dispatcher request bound state complete=0 missing=0 invalid=0 stale=false selected
    number "$run" && [ "$attempt" = 1 ] || fail 'only original worker results are reportable'
    api "repos/$repository/actions/runs/$run/attempts/$attempt" > "$work/worker.json"
    workflow_id=$(api "repos/$repository/actions/workflows/bench-run.yml" | jq -er '.id')
    number "$workflow_id" || fail 'missing worker workflow'
    jq -e --argjson run "$run" --argjson workflow "$workflow_id" '
        .id == $run and .run_attempt == 1 and .workflow_id == $workflow and
        .path == ".github/workflows/bench-run.yml" and .event == "workflow_run" and
        .head_branch == "main" and .head_repository.id == 1421805693 and
        .repository.id == 1421805693 and .status == "completed" and
        (.display_title | test("^Bench request [1-9][0-9]{0,15}$"))
    ' "$work/worker.json" > /dev/null || fail 'untrusted result workflow'
    dispatcher=$(jq -er '.display_title | ltrimstr("Bench request ")' "$work/worker.json")
    # A rejected/unrelated command has no immutable request artifact and nothing
    # to update. Record the absence in this hosted job; it cannot create numbers.
    # A fresh Bash process keeps errexit effective inside source verification;
    # testing a function/subshell directly would suppress it in nested helpers.
    if ! bash "$root/tools/ci/bench-request.sh" source-report "$work" "$dispatcher" 1; then
        printf 'No valid accepted request could be recovered; no result comment was changed.\n' > "$work/unavailable.md"
        summary "$work/unavailable.md"
        exit 0
    fi
    request=$work/request/request.tsv
    bound=$(worker_binding)
    if [ -n "$bound" ] && [ "$bound" != "$run" ]; then
        printf 'This duplicate worker owns no request; the actual worker retains its result.\n' > "$work/duplicate.md"
        summary "$work/duplicate.md"
        exit 0
    fi
    # Reconstruct the declared coverage from its pinned workflow; missing
    # artifacts cannot shrink the denominator.
    recipe_reader "$(kv "$request" controller)"
    git -C "$root" show "$(kv "$request" controller):.github/workflows/9700x.yml" > "$work/workflow.yml"
    "$work/bench-run" plan --mode "$(kv "$request" mode)" --selection "$work/request/selection.txt" \
        --workflow "$work/workflow.yml" --directory "$work/plan" > "$work/matrix.json"
    selected=$(jq -er '.include | length' "$work/matrix.json")
    api "repos/$repository/actions/runs/$run/artifacts?per_page=100" > "$work/artifacts.json"
    jq -e '.total_count <= 100' "$work/artifacts.json" > /dev/null || fail 'incomplete result artifact listing'
    : > "$work/rows.md"
    local group name id quality_block= quality_summary= portfolio_block= portfolio_summary=
    local runtime= block_runtime seen_runtime=false
    if [ -f "$work/plan/program-quality-block.txt" ]; then
        quality_block=$(cat "$work/plan/program-quality-block.txt")
        quality_summary='Generated-program portfolio `generated-programs-v1` (targeted): **invalid_incomplete**, 0/5 cases verified.'
    fi
    local mode
    mode=$(kv "$request" mode)
    if { [ "$mode" = compare ] || { [ "$mode" = named ] && [ "$(kv "$request" selector)" = compile_time ]; }; } &&
        git -C "$root" cat-file -e "$(kv "$request" controller):tools/ci/compiler-portfolio-profile.sh" 2> /dev/null; then
        portfolio_block=$(awk -F '\t' '$2 == "compile_time" {print $1}' "$work/plan/blocks.tsv")
        if [ -n "$portfolio_block" ]; then portfolio_summary='Targeted compiler portfolio v1 was incomplete or unavailable.'; fi
    fi
    while IFS= read -r group; do
        [[ "$group" =~ ^[a-z0-9_-]{1,64}$ ]] || fail 'invalid planned group'
        name="bench-result-$(kv "$request" key)-$group-$attempt"
        id=$(jq -er --arg name "$name" --argjson run "$run" '
            [.artifacts[] | select(.name == $name and .expired == false and .workflow_run.id == $run and .size_in_bytes <= 33554432)] |
            if length == 1 then .[0].id else empty end' "$work/artifacts.json") || id=
        if [ -z "$id" ]; then
            printf '| %s | unavailable | — | — | — | Missing or expired evidence |\n' "$group" >> "$work/rows.md"
            missing=$((missing + 1))
            continue
        fi
        local record=$work/record-$group.json
        if ! (result_record "$id" "$record") || ! valid_result "$record" "$request" "$group" ||
            ! replay_result "$record" "$(kv "$request" mode)"; then
            printf '| %s | invalid | — | — | — | Identity, format or evidence mismatch |\n' "$group" >> "$work/rows.md"
            invalid=$((invalid + 1))
            continue
        fi
        [ "$(jq -er '.control_tree' "$record")" = "$(git -C "$root" rev-parse "$(kv "$request" controller)^{tree}")" ] ||
            { invalid=$((invalid + 1)); printf '| %s | invalid | — | — | — | Controller tree mismatch |\n' "$group" >> "$work/rows.md"; continue; }
        block_runtime=$(jq -r '.bundle_runtime_sha256 // ""' "$record")
        if [ "$seen_runtime" = true ] && [ "$runtime" != "$block_runtime" ]; then
            printf '| %s | invalid | — | — | — | Installed runtime differs between blocks |\n' "$group" >> "$work/rows.md"
            invalid=$((invalid + 1))
            continue
        fi
        runtime=$block_runtime
        seen_runtime=true
        # Every metric must belong to this exact block, once. A failed block
        # may retain a prefix; a complete one must cover its entire declaration.
        awk -F '\t' -v block="$group" '$1 == block {print $2}' "$work/plan/blocks.tsv" | LC_ALL=C sort > "$work/expected-groups"
        jq -r '.metrics[].group' "$record" | LC_ALL=C sort > "$work/actual-groups"
        if [ "$(sort -u "$work/actual-groups" | wc -l)" != "$(wc -l < "$work/actual-groups")" ] ||
            [ -n "$(comm -23 "$work/actual-groups" "$work/expected-groups")" ] ||
            { [ "$(jq -r '.status' "$record")" = complete ] && ! cmp -s "$work/actual-groups" "$work/expected-groups"; }; then
            printf '| %s | invalid | — | — | — | Declared coverage mismatch |\n' "$group" >> "$work/rows.md"
            invalid=$((invalid + 1))
            continue
        fi
        if [ "$group" = "$quality_block" ]; then
            local verified_quality
            if verified_quality=$(replay_program_quality "$request" "$work/program-quality"); then
                quality_summary=$verified_quality
            fi
        fi
        if [ "$(jq -r '.status' "$record")" = complete ]; then
            complete=$((complete + 1))
        else
            invalid=$((invalid + 1))
            printf '| %s | incomplete | — | — | — | Build, smoke, capture or cleanup failed; partial rows are diagnostic |\n' "$group" >> "$work/rows.md"
        fi
        if [ "$group" = "$portfolio_block" ] && [ "$(jq -r '.status' "$record")" = complete ]; then
            local verified_portfolio
            if verified_portfolio=$(replay_compiler_portfolio "$request" "$work/compiler-portfolio"); then
                portfolio_summary=$verified_portfolio
            fi
        fi
        jq -r --arg mode "$(kv "$request" mode)" '
            .metrics[] |
            if .status != "complete" then
                "| \(.group) | incomplete | — | — | — | No valid matched sample set |"
            elif $mode == "compare" then
                "| \(.group) | \(.values.main.median) | \(.values.head.median) | \(.delta_percent)% | \(.values.head.samples) | Head range \(.values.head.min)–\(.values.head.max) ms; A/A drift \(.control_delta_percent)% |"
            else
                "| \(.group) | — | \(.values.head.median) | — | \(.values.head.samples) | Head range \(.values.head.min)–\(.values.head.max) ms |"
            end
        ' "$record" >> "$work/rows.md"
    done < <(jq -r '.include[].group' "$work/matrix.json")
    if ! api "repos/$repository/pulls/$(kv "$request" pr)" > "$work/report-pr.json" ||
        ! jq -e --arg head "$(kv "$request" head)" --arg base "$(kv "$request" base)" '
        .state == "open" and .head.sha == $head and .base.sha == $base and .base.ref == "main" and
        .head.repo.id == 1421805693 and .base.repo.id == 1421805693
    ' "$work/report-pr.json" > /dev/null; then stale=true; fi
    if ! api "repos/$repository/issues/comments/$(kv "$request" comment_id)" > "$work/report-command.json" ||
        ! jq -e '.created_at == .updated_at' "$work/report-command.json" > /dev/null; then stale=true; fi
    state=completed
    case "$(jq -er '.conclusion' "$work/worker.json")" in
        success) if [ "$invalid" -ne 0 ] || [ "$missing" -ne 0 ] || { [ "$complete" -eq 0 ] && [ "$selected" -ne 0 ]; }; then state=failed; fi ;;
        cancelled) state=cancelled ;;
        *) state=failed ;;
    esac
    {
        printf '### Requested PR benchmarks\n\n'
        printf 'Head: %s (tree %s). Base: %s (tree %s).\n\n' \
            "$(kv "$request" head)" "$(kv "$request" head_tree)" "$(kv "$request" base)" "$(kv "$request" base_tree)"
        printf 'Candidate: PR head only. Controller: %s. Request: %s.\n\n' "$(kv "$request" controller)" "$(kv "$request" key)"
        if [ -n "$runtime" ]; then printf 'Verified installed runtime SHA-256 `%s`.\n\n' "$runtime"; fi
        if [ "$stale" = true ]; then printf '**Stale:** the PR or request changed, was closed/removed, or could not be revalidated. These observations remain attached to the revisions above.\n\n'; fi
        printf 'Outcome: **%s**; %s complete blocks, %s incomplete/invalid, %s unavailable. Completion is not a regression-budget verdict.\n\n' \
            "$state" "$complete" "$invalid" "$missing"
        if [ "$selected" -eq 0 ]; then printf '**Not measured:** no existing benchmark recipes were selected by these paths, so no native job was requested.\n\n'; fi
        printf 'Whole benchmark-recipe wall time in **milliseconds**, median; lower is better. A negative signed delta means lower observed latency; a positive delta means higher observed latency. These descriptive differences are not classified as improvements or regressions.\n\n'
        printf '| Benchmark / group | Base ms | PR ms | Signed delta | Samples | Variability / coverage |\n'
        printf '| --- | ---: | ---: | ---: | ---: | --- |\n'
        cat "$work/rows.md"
        if [ -n "$quality_summary" ]; then printf '\n%s\n' "$quality_summary"; fi
        if [ -n "$portfolio_summary" ]; then printf '\n#### Targeted compiler portfolio v1\n\n%s\n' "$portfolio_summary"; fi
        printf '\nRanges are observed minima/maxima, not confidence intervals. Repeated process samples share one build layout. Startup, internal validation/repetitions, and external reference tools are included. Kernel-level numeric output is retained in the raw logs.\n\n'
        printf '[Run and raw evidence artifacts](https://github.com/%s/actions/runs/%s) · [Request](https://github.com/%s/actions/runs/%s). Artifacts retain 90 days; preserve long-lived measurements in buster-performance.\n' "$repository" "$run" "$repository" "$dispatcher"
        footer "$request"
        printf '\n<!-- buster-bench-v1\t%s -->\n' "$(history_row "$request" "$state")"
        if [ -n "$bound" ]; then printf '<!-- buster-bench-worker\t%s -->\n' "$bound"; fi
    } > "$work/report.md"
    [ "$(stat -c %s "$work/report.md")" -le 60000 ] || fail 'result comment exceeds bound'
    update_body "$(kv "$work/request/origin.tsv" receipt)" "$work/report.md"
    summary "$work/report.md"
}

case "$command" in
    probe) probe "$@" ;;
    request) request "$@" ;;
    admit) admit "$@" ;;
    claim) claim "$@" ;;
    preflight) preflight "$@" ;;
    report) report "$@" ;;
    source-report) [ "$#" -eq 2 ]; source_request "$1" "$2" "$work/request" historical ;;
    *) fail 'unknown operation' ;;
esac
