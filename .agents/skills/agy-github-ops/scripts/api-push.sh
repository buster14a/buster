#!/usr/bin/env bash
# Push linear local commits (base..HEAD) to GitHub via the Git Data API using
# Authorization: Bearer $GH_TOKEN (for Antigravity cloud VMs where `git push`
# gets 401/403).
#
# Safety invariants:
#   - Validates before any API write that base_ref is an ancestor of HEAD and
#     that base_ref..HEAD is strictly linear (no merge commits).
#   - Verifies every recreated remote tree SHA matches the local commit tree.
#   - Refuses blind force pushes; non-fast-forward updates require
#     `--force-with-lease <expected-old-sha>` (still forbidden on main/master).
#   - Never runs `git reset --hard` or discards uncommitted/staged edits. Local
#     ref alignment runs only when on <branch>, `origin` matches <owner/repo>,
#     the worktree/index is completely clean, and fetched FETCH_HEAD matches
#     the exact commit SHA we just uploaded (failing if a concurrent push moved
#     the remote ref).
#
# Usage:
#   api-push.sh [--force-with-lease <expected-old-sha>] <owner/repo> <branch> [base-ref]

set -euo pipefail

expected_old_sha=""
force=false
while [ "$#" -gt 0 ]; do
    case "$1" in
    --force-with-lease)
        if [ "$#" -lt 2 ] || [ -z "${2:-}" ]; then
            echo "api-push: --force-with-lease requires <expected-old-sha>" >&2
            exit 2
        fi
        force=true
        expected_old_sha=$2
        shift 2
        ;;
    --force-with-lease=*)
        force=true
        expected_old_sha=${1#--force-with-lease=}
        if [ -z "$expected_old_sha" ]; then
            echo "api-push: --force-with-lease requires a non-empty SHA" >&2
            exit 2
        fi
        shift
        ;;
    --force|-f)
        echo "api-push: blind --force is disabled; use --force-with-lease <expected-old-sha>" >&2
        exit 2
        ;;
    --)
        shift
        break
        ;;
    -*)
        echo "api-push: unknown option '$1'" >&2
        exit 2
        ;;
    *)
        break
        ;;
    esac
done

if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "Usage: api-push.sh [--force-with-lease <expected-old-sha>] <owner/repo> <branch> [base-ref]" >&2
    exit 2
fi

repo=$1
branch=$2
base_ref=${3:-origin/main}

if ! printf '%s' "$repo" | grep -qE '^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$'; then
    echo "api-push: invalid owner/repo '$repo'" >&2
    exit 2
fi

if [ "$force" = true ] && { [ "$branch" = "main" ] || [ "$branch" = "master" ]; }; then
    echo "api-push: refusing non-fast-forward update on $branch" >&2
    exit 1
fi

if [ -z "${GH_TOKEN:-}" ]; then
    echo "api-push: GH_TOKEN is not set" >&2
    exit 1
fi

command -v jq > /dev/null 2>&1 || { echo "api-push: jq is required" >&2; exit 1; }
command -v curl > /dev/null 2>&1 || { echo "api-push: curl is required" >&2; exit 1; }

# Validate base_ref and strictly linear history BEFORE making any API writes.
base_sha=$(git rev-parse --verify "${base_ref}^{commit}")
head_sha=$(git rev-parse --verify "HEAD^{commit}")

if ! git merge-base --is-ancestor "$base_sha" "$head_sha"; then
    echo "api-push: base ref '$base_ref' ($base_sha) is not an ancestor of HEAD ($head_sha)" >&2
    exit 1
fi

mapfile -t commits < <(git rev-list --reverse "$base_sha..$head_sha")
if [ "${#commits[@]}" -eq 0 ]; then
    echo "api-push: no commits in $base_ref..HEAD" >&2
    exit 1
fi

check_prev=$base_sha
for commit_sha in "${commits[@]}"; do
    read -r _self p1 p2 _rest <<< "$(git rev-list --parents -n 1 "$commit_sha")"
    if [ -n "${p2:-}" ] || [ "${p1:-}" != "$check_prev" ]; then
        echo "api-push: non-linear history or merge commit at $commit_sha (only linear ranges are supported)" >&2
        exit 1
    fi
    check_prev=$commit_sha
done

api()
{
    local method=$1
    local path=$2
    local body_file=${3:-}
    local tmp_out
    tmp_out=$(mktemp)
    local http_code
    if [ -n "$body_file" ]; then
        http_code=$(curl -sS -o "$tmp_out" -w '%{http_code}' -X "$method" \
            -H "Authorization: Bearer $GH_TOKEN" \
            -H "Accept: application/vnd.github+json" \
            -H "X-GitHub-Api-Version: 2022-11-28" \
            -H "Content-Type: application/json" \
            "https://api.github.com/repos/$repo$path" \
            --data-binary "@$body_file")
    else
        http_code=$(curl -sS -o "$tmp_out" -w '%{http_code}' -X "$method" \
            -H "Authorization: Bearer $GH_TOKEN" \
            -H "Accept: application/vnd.github+json" \
            -H "X-GitHub-Api-Version: 2022-11-28" \
            "https://api.github.com/repos/$repo$path")
    fi
    if [ "$http_code" -lt 200 ] || [ "$http_code" -ge 300 ]; then
        echo "api-push: $method $path failed (HTTP $http_code):" >&2
        cat "$tmp_out" >&2
        rm -f "$tmp_out"
        return 1
    fi
    cat "$tmp_out"
    rm -f "$tmp_out"
}

tmp_dir=$(mktemp -d /tmp/agy-api-push.XXXXXX)
trap 'rm -rf -- "$tmp_dir"' EXIT

# Check lease expectation BEFORE uploading blobs/commits.
ref_exists=false
remote_old_sha=""
if ref_json=$(api GET "/git/ref/heads/$branch" 2> /dev/null); then
    ref_exists=true
    remote_old_sha=$(printf '%s' "$ref_json" | jq -r '.object.sha // ""')
fi

if [ "$force" = true ]; then
    if [ "$ref_exists" != true ]; then
        echo "api-push: --force-with-lease expected $expected_old_sha, but refs/heads/$branch does not exist" >&2
        exit 1
    fi
    if [ "$remote_old_sha" != "$expected_old_sha" ]; then
        echo "api-push: lease mismatch on refs/heads/$branch: remote is $remote_old_sha, expected $expected_old_sha" >&2
        exit 1
    fi
fi

remote_parent=$base_sha
prev_local=$base_sha
parent_tree=$(git rev-parse "${base_sha}^{tree}")

for commit_sha in "${commits[@]}"; do
    local_tree=$(git rev-parse "${commit_sha}^{tree}")
    entries_file="$tmp_dir/entries.jsonl"
    : > "$entries_file"

    while IFS= read -r -d '' meta && IFS= read -r -d '' path; do
        read -r _old_mode new_mode _old_sha _new_sha status <<< "${meta#:}"
        if [ "$status" = "D" ]; then
            jq -cn --arg path "$path" '{path:$path, mode:"100644", type:"blob", sha:null}' >> "$entries_file"
        else
            blob_req="$tmp_dir/blob-req.json"
            git show "$commit_sha:$path" | base64 -w 0 > "$tmp_dir/blob.b64"
            jq -Rn --rawfile content "$tmp_dir/blob.b64" '{content:$content, encoding:"base64"}' > "$blob_req"
            blob_sha=$(api POST "/git/blobs" "$blob_req" | jq -r '.sha')
            jq -cn --arg path "$path" --arg mode "$new_mode" --arg sha "$blob_sha" \
                '{path:$path, mode:$mode, type:"blob", sha:$sha}' >> "$entries_file"
        fi
    done < <(git diff --raw --no-renames -z "$prev_local" "$commit_sha")

    tree_req="$tmp_dir/tree-req.json"
    jq -s --arg base_tree "$parent_tree" '{base_tree:$base_tree, tree:.}' "$entries_file" > "$tree_req"
    remote_tree=$(api POST "/git/trees" "$tree_req" | jq -r '.sha')

    if [ "$remote_tree" != "$local_tree" ]; then
        echo "api-push: tree SHA mismatch on $commit_sha: remote $remote_tree != local $local_tree" >&2
        exit 1
    fi

    author_name=$(git log -1 --format='%an' "$commit_sha")
    author_email=$(git log -1 --format='%ae' "$commit_sha")
    author_date=$(git log -1 --format='%aI' "$commit_sha")
    committer_name=$(git log -1 --format='%cn' "$commit_sha")
    committer_email=$(git log -1 --format='%ce' "$commit_sha")
    committer_date=$(git log -1 --format='%cI' "$commit_sha")
    git log -1 --format='%B' "$commit_sha" > "$tmp_dir/commit-msg.txt"

    commit_req="$tmp_dir/commit-req.json"
    jq -n \
        --rawfile message "$tmp_dir/commit-msg.txt" \
        --arg tree "$remote_tree" \
        --arg parent "$remote_parent" \
        --arg an "$author_name" --arg ae "$author_email" --arg ad "$author_date" \
        --arg cn "$committer_name" --arg ce "$committer_email" --arg cd "$committer_date" \
        '{
            message: $message,
            tree: $tree,
            parents: [$parent],
            author: {name:$an, email:$ae, date:$ad},
            committer: {name:$cn, email:$ce, date:$cd}
        }' > "$commit_req"

    remote_parent=$(api POST "/git/commits" "$commit_req" | jq -r '.sha')
    parent_tree=$remote_tree
    prev_local=$commit_sha
done

ref_req="$tmp_dir/ref-req.json"
if [ "$ref_exists" = true ]; then
    # Re-check lease immediately before PATCH on force-with-lease updates.
    if [ "$force" = true ]; then
        latest_sha=$(api GET "/git/ref/heads/$branch" | jq -r '.object.sha // ""')
        if [ "$latest_sha" != "$expected_old_sha" ]; then
            echo "api-push: concurrent change on refs/heads/$branch: remote is $latest_sha, expected $expected_old_sha" >&2
            exit 1
        fi
    fi
    jq -n --arg sha "$remote_parent" --argjson force "$force" '{sha:$sha, force:$force}' > "$ref_req"
    api PATCH "/git/refs/heads/$branch" "$ref_req" > /dev/null
else
    jq -n --arg ref "refs/heads/$branch" --arg sha "$remote_parent" '{ref:$ref, sha:$sha}' > "$ref_req"
    api POST "/git/refs" "$ref_req" > /dev/null
fi

# Non-destructive local branch alignment: only when on <branch>, origin points
# to <owner/repo>, the worktree/index is completely clean, and the fetched ref
# equals the exact uploaded SHA with identical tree.
local_synced=false
sync_note="skipped"
current_branch=$(git symbolic-ref -q --short HEAD || true)
origin_url=$(git remote get-url origin 2> /dev/null || true)
origin_matches=false
if printf '%s' "$origin_url" | grep -qE "(github\.com[:/]|^file://.*/|/)${repo}(\.git)?$"; then
    origin_matches=true
fi

if [ "$current_branch" != "$branch" ]; then
    sync_note="not on target branch ($current_branch != $branch)"
elif [ "$origin_matches" != true ]; then
    sync_note="origin ($origin_url) does not match $repo"
elif [ -n "$(git status --porcelain)" ]; then
    sync_note="worktree or index is dirty; skipped local alignment to preserve local changes"
else
    env -u GH_TOKEN git fetch -q origin "$branch"
    fetched_sha=$(git rev-parse FETCH_HEAD)
    if [ "$fetched_sha" != "$remote_parent" ]; then
        echo "api-push: concurrent update detected after push: fetched $fetched_sha != pushed $remote_parent" >&2
        exit 1
    fi
    fetched_tree=$(git rev-parse "${fetched_sha}^{tree}")
    if [ "$fetched_tree" != "$parent_tree" ]; then
        echo "api-push: fetched tree $fetched_tree != pushed tree $parent_tree" >&2
        exit 1
    fi
    git reset --merge -q "$fetched_sha"
    local_synced=true
    sync_note="aligned cleanly to $fetched_sha"
fi

jq -n --arg repo "$repo" --arg branch "$branch" --arg sha "$remote_parent" --arg tree "$parent_tree" \
    --argjson count "${#commits[@]}" --argjson local_synced "$local_synced" --arg sync_note "$sync_note" \
    '{repo:$repo, branch:$branch, head:$sha, tree:$tree, commits_pushed:$count, local_synced:$local_synced, sync_note:$sync_note}'
