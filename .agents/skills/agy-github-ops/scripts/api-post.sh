#!/usr/bin/env bash
# Post pull requests, comments, or reviews to GitHub via Bearer $GH_TOKEN
# (for Antigravity cloud VMs) after checking that the body includes the required
# Agent session and Model attribution footer.
#
# Usage:
#   api-post.sh pr      <owner/repo> <head> <base> <title> <body-file>
#   api-post.sh comment <owner/repo> <number> <body-file>
#   api-post.sh review  <owner/repo> <number> <COMMENT|APPROVE|REQUEST_CHANGES> <body-file>

set -euo pipefail

if [ "$#" -lt 4 ]; then
    echo "Usage: api-post.sh <pr|comment|review> ..." >&2
    exit 2
fi

if [ -z "${GH_TOKEN:-}" ]; then
    echo "api-post: GH_TOKEN is not set" >&2
    exit 1
fi

command -v jq > /dev/null 2>&1 || { echo "api-post: jq is required" >&2; exit 1; }
command -v curl > /dev/null 2>&1 || { echo "api-post: curl is required" >&2; exit 1; }

check_footer()
{
    local body_file=$1
    if [ ! -f "$body_file" ]; then
        echo "api-post: body file not found: $body_file" >&2
        exit 1
    fi
    if ! grep -q '^Agent session:' "$body_file" || ! grep -q '^Model:' "$body_file"; then
        echo "api-post: body must include 'Agent session:' and 'Model:' attribution lines (AGENTS.md)" >&2
        exit 1
    fi
}

post_json()
{
    local url=$1
    local req_file=$2
    local tmp_out
    tmp_out=$(mktemp)
    local http_code
    http_code=$(curl -sS -o "$tmp_out" -w '%{http_code}' -X POST \
        -H "Authorization: Bearer $GH_TOKEN" \
        -H "Accept: application/vnd.github+json" \
        -H "X-GitHub-Api-Version: 2022-11-28" \
        -H "Content-Type: application/json" \
        "$url" \
        --data-binary "@$req_file")
    if [ "$http_code" -lt 200 ] || [ "$http_code" -ge 300 ]; then
        echo "api-post: POST $url failed (HTTP $http_code):" >&2
        cat "$tmp_out" >&2
        rm -f "$tmp_out"
        exit 1
    fi
    cat "$tmp_out"
    rm -f "$tmp_out"
}

tmp_req=$(mktemp /tmp/agy-api-post.XXXXXX.json)
trap 'rm -f -- "$tmp_req"' EXIT

mode=$1
shift

case "$mode" in
pr)
    if [ "$#" -ne 5 ]; then
        echo "Usage: api-post.sh pr <owner/repo> <head> <base> <title> <body-file>" >&2
        exit 2
    fi
    repo=$1; head=$2; base=$3; title=$4; body_file=$5
    check_footer "$body_file"
    jq -n --arg title "$title" --arg head "$head" --arg base "$base" --rawfile body "$body_file" \
        '{title:$title, head:$head, base:$base, body:$body}' > "$tmp_req"
    post_json "https://api.github.com/repos/$repo/pulls" "$tmp_req" | jq '{number, html_url, state, head: .head.sha}'
    ;;
comment)
    if [ "$#" -ne 3 ]; then
        echo "Usage: api-post.sh comment <owner/repo> <number> <body-file>" >&2
        exit 2
    fi
    repo=$1; number=$2; body_file=$3
    check_footer "$body_file"
    jq -n --rawfile body "$body_file" '{body:$body}' > "$tmp_req"
    post_json "https://api.github.com/repos/$repo/issues/$number/comments" "$tmp_req" | jq '{id, html_url}'
    ;;
review)
    if [ "$#" -ne 4 ]; then
        echo "Usage: api-post.sh review <owner/repo> <number> <EVENT> <body-file>" >&2
        exit 2
    fi
    repo=$1; number=$2; event=$3; body_file=$4
    check_footer "$body_file"
    jq -n --arg event "$event" --rawfile body "$body_file" '{event:$event, body:$body}' > "$tmp_req"
    post_json "https://api.github.com/repos/$repo/pulls/$number/reviews" "$tmp_req" | jq '{id, state, html_url}'
    ;;
*)
    echo "api-post: unknown mode '$mode' (expected pr, comment, or review)" >&2
    exit 2
    ;;
esac
