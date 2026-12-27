#!/usr/bin/env bash
# Zero-output-cost PR review routing and issue triage via Google's Gemini
# Decisions API (gemini-decision-2). Reads item text/JSON from stdin and prints
# JSON scores.
#
# External data notice: stdin content is sent to Google's external Gemini API
# endpoint (https://generativelanguage.googleapis.com/v1beta/decisions). Do not
# pipe secrets, private credentials, or non-public tokens into this script.
#
# Usage:
#   score-decisions.sh <pr|issue> < item.txt

set -euo pipefail

if [ "$#" -ne 1 ] || { [ "$1" != "pr" ] && [ "$1" != "issue" ]; }; then
    echo "Usage: score-decisions.sh <pr|issue> < input.txt" >&2
    exit 2
fi

if [ -z "${GEMINI_API_KEY:-}" ]; then
    echo "score-decisions: GEMINI_API_KEY is not set" >&2
    exit 1
fi

command -v jq > /dev/null 2>&1 || { echo "score-decisions: jq is required" >&2; exit 1; }
command -v curl > /dev/null 2>&1 || { echo "score-decisions: curl is required" >&2; exit 1; }

mode=$1
model=${BUSTER_DECISION_MODEL:-models/gemini-decision-2}
if ! printf '%s' "$model" | grep -qE '^models/gemini-decision-[0-9A-Za-z._-]+$'; then
    echo "score-decisions: invalid BUSTER_DECISION_MODEL '$model' (must match models/gemini-decision-*)" >&2
    exit 2
fi

# Always send GEMINI_API_KEY only to Google's official Decisions API endpoint.
readonly endpoint="https://generativelanguage.googleapis.com/v1beta/decisions"

tmp_dir=$(mktemp -d /tmp/agy-decision.XXXXXX)
trap 'rm -rf -- "$tmp_dir"' EXIT

cat > "$tmp_dir/input.txt"
if [ ! -s "$tmp_dir/input.txt" ]; then
    echo "score-decisions: stdin input is empty" >&2
    exit 1
fi

if [ "$mode" = "pr" ]; then
    questions='[
      {"id":"touches_hot_path","type":"noul","prompt":"Does this pull request modify wavefront compiler codegen, register allocation, SIMD hot paths, or linker critical loops?"},
      {"id":"silent_miscompile_risk","type":"noul","prompt":"Could a subtle bug in this pull request cause a silent miscompile, ABI mismatch, or wrong linked output?"},
      {"id":"needs_9700x_timing","type":"noul","prompt":"Does this pull request modify a default compile or link execution path that requires a Ryzen 7 9700X main-vs-head comparison?"},
      {"id":"review_tier","type":"choice","options":["dots_only","neon_xhigh","astra_xhigh"],"prompt":"Which review tier best fits this pull request: dots_only for routine/docs/tests, neon_xhigh for codegen/optimizer/hot-path PRs, or astra_xhigh for high-risk algorithmic or silent-miscompile changes?"}
    ]'
else
    questions='[
      {"id":"moot_deleted_path","type":"noul","prompt":"Does this issue ONLY concern deleted legacy C compile paths (tape, Tier 0, Tier 1, old IR/C frontend removed in #5156)?"},
      {"id":"single_core_0c","type":"noul","prompt":"Does this issue directly improve single-core 0C compile throughput or C17 correctness on the wavefront engine?"},
      {"id":"contained_for_neon","type":"noul","prompt":"Is this a self-contained fix, kernel, or port with a clear verification oracle rather than an open-ended architecture redesign?"},
      {"id":"priority","type":"score","levels":["1","2","3","4","5"],"prompt":"Priority for buster (1=low/trivial, 5=high-impact correctness or single-core 0C throughput win)."}
    ]'
fi

jq -n \
    --arg model "$model" \
    --rawfile text "$tmp_dir/input.txt" \
    --argjson questions "$questions" \
    '{model:$model, input:{parts:[{text:$text}]}, questions:$questions}' > "$tmp_dir/req.json"

http_code=$(curl -sS -o "$tmp_dir/resp.json" -w '%{http_code}' -X POST \
    -H "Content-Type: application/json" \
    -H "x-goog-api-key: $GEMINI_API_KEY" \
    "$endpoint" \
    --data-binary "@$tmp_dir/req.json")

if [ "$http_code" -lt 200 ] || [ "$http_code" -ge 300 ]; then
    echo "score-decisions: Decisions API failed (HTTP $http_code):" >&2
    cat "$tmp_dir/resp.json" >&2
    exit 1
fi

jq . "$tmp_dir/resp.json"
