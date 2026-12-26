#!/usr/bin/env bash
# Push local commits (base..HEAD) to GitHub via the Git Data API using
# Authorization: Bearer $GH_TOKEN (for Antigravity cloud VMs where `git push`
# gets 401/403). Verifies every recreated tree SHA matches the local commit tree.
#
# Usage:
#   api-push.sh [--force] <owner/repo> <branch> [base-ref]

set -euo pipefail

force=false
if [ "${1:-}" = "--force" ]; then
    force=true
    shift
fi

if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "Usage: api-push.sh [--force] <owner/repo> <branch> [base-ref]" >&2
    exit 2
fi

repo=$1
branch=$2
base_ref=${3:-origin/main}

if [ "$force" = true ] && { [ "$branch" = "main" ] || [ "$branch" = "master" ]; }; then
    echo "api-push: refusing --force on $branch" >&2
    exit 1
fi

if [ -z "${GH_TOKEN:-}" ]; then
    echo "api-push: GH_TOKEN is not set" >&2
    exit 1
fi

command -v jq > /dev/null 2>&1 || { echo "api-push: jq is required" >&2; exit 1; }
command -v curl > /dev/null 2>&1 || { echo "api-push: curl is required" >&2; exit 1; }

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

base_sha=$(git rev-parse "$base_ref")
mapfile -t commits < <(git rev-list --reverse "$base_sha..HEAD")
if [ "${#commits[@]}" -eq 0 ]; then
    echo "api-push: no commits in $base_ref..HEAD" >&2
    exit 1
fi

remote_parent=$base_sha
prev_local=$base_sha
parent_tree=$(git rev-parse "${base_sha}^{tree}")

for commit_sha in "${commits[@]}"; do
    local_tree=$(git rev-parse "${commit_sha}^{tree}")
    entries_file="$tmp_dir/entries.jsonl"
    : > "$entries_file"

    while IFS= read -r -d '' meta && IFS= read -r -d '' path; do
        # Format of --raw: ":old_mode new_mode old_sha new_sha status"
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
if api GET "/git/ref/heads/$branch" > /dev/null 2>&1; then
    jq -n --arg sha "$remote_parent" --argjson force "$force" '{sha:$sha, force:$force}' > "$ref_req"
    api PATCH "/git/refs/heads/$branch" "$ref_req" > /dev/null
else
    jq -n --arg ref "refs/heads/$branch" --arg sha "$remote_parent" '{ref:$ref, sha:$sha}' > "$ref_req"
    api POST "/git/refs" "$ref_req" > /dev/null
fi

# Align local checkout to the exact remote API commit when on the target branch.
current_branch=$(git symbolic-ref -q --short HEAD || true)
if [ "$current_branch" = "$branch" ]; then
    env -u GH_TOKEN git fetch -q origin "$branch"
    git reset --hard -q FETCH_HEAD
fi

jq -n --arg repo "$repo" --arg branch "$branch" --arg sha "$remote_parent" --arg tree "$parent_tree" \
    --argjson count "${#commits[@]}" \
    '{repo:$repo, branch:$branch, head:$sha, tree:$tree, commits_pushed:$count}'
