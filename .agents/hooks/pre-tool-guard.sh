#!/usr/bin/env bash
# Antigravity PreToolUse best-effort safety lint for run_command (docs/commands/antigravity.md).
#
# This hook is a local safety lint that catches common mistakes early; it does
# not replace the shared host lock (~/buster-fast-bench/exclusive.sh) or remote
# branch protection.
#
# Antigravity user/workspace PreToolUse hooks fail open on non-zero exit codes.
# Every block MUST exit 0 and emit {"decision":"deny","reason":"..."} on stdout.

set -euo pipefail

allow()
{
    printf '{"decision":"allow"}\n'
    exit 0
}

deny()
{
    jq -cn --arg r "$1" '{decision:"deny", reason:$r}'
    exit 0
}

command -v jq > /dev/null 2>&1 || allow

payload=$(cat)
[ -n "$payload" ] || allow

cmd=$(printf '%s' "$payload" | jq -r '.toolCall.args.CommandLine // ""' 2> /dev/null) || allow
[ -n "$cmd" ] || allow

marker=${BUSTER_AGY_MARKER:-/opt/antigravity}

# Split top-level compound separators (&&, ||, ;, |, newline) while keeping
# single-quoted, double-quoted, and backslash-escaped strings intact so quoted
# remote SSH commands (e.g. `ssh david@benchpress 'cd dir && ./build.sh'`) stay
# together with their ssh host in one segment.
segments=$(awk '
BEGIN {
    sq = 0; dq = 0; esc = 0; buf = "";
}
{
    line = $0;
    n = length(line);
    for (i = 1; i <= n; i++) {
        c = substr(line, i, 1);
        nextc = (i < n) ? substr(line, i + 1, 1) : "";
        if (esc) {
            buf = buf c;
            esc = 0;
        } else if (sq) {
            buf = buf c;
            if (c == "\047") sq = 0;
        } else if (dq) {
            buf = buf c;
            if (c == "\\") esc = 1;
            else if (c == "\"") dq = 0;
        } else if (c == "\\") {
            buf = buf c;
            esc = 1;
        } else if (c == "\047") {
            buf = buf c;
            sq = 1;
        } else if (c == "\"") {
            buf = buf c;
            dq = 1;
        } else if (c == ";" || c == "|") {
            print buf;
            buf = "";
            if (c == "|" && nextc == "|") i++;
        } else if (c == "&" && nextc == "&") {
            print buf;
            buf = "";
            i++;
        } else {
            buf = buf c;
        }
    }
    if (!sq && !dq && !esc) {
        print buf;
        buf = "";
    } else {
        buf = buf "\n";
    }
}
END {
    if (length(buf) > 0) print buf;
}
' <<< "$cmd")

while IFS= read -r seg; do
    trimmed=$(printf '%s' "$seg" | sed -E 's/^[[:space:]]+//')
    [ -n "$trimmed" ] || continue

    # 1. Block --no-verify on git commit/merge/cherry-pick (DCO hook bypass).
    if printf '%s' "$trimmed" | grep -qE '^([A-Za-z_][A-Za-z0-9_]*=[^[:space:]]*[[:space:]]+)*git([[:space:]]+-[A-Za-z]([[:space:]]+[^[:space:]]+)?)*[[:space:]]+(commit|merge|cherry-pick)([[:space:]]|$)' &&
       printf '%s' "$trimmed" | grep -qE '[[:space:]]--no-verify([[:space:]]|$)'; then
        deny "Blocked: never bypass DCO commit hooks with --no-verify (AGENTS.md, David's sign-off)."
    fi

    # 2. Block force-push targeting main or master (including HEAD:main and +HEAD:main).
    if printf '%s' "$trimmed" | grep -qE '^([A-Za-z_][A-Za-z0-9_]*=[^[:space:]]*[[:space:]]+)*git([[:space:]]+-[A-Za-z]([[:space:]]+[^[:space:]]+)?)*[[:space:]]+push([[:space:]]|$)'; then
        if printf '%s' "$trimmed" | grep -qE '[[:space:]](--force|-f|--force-with-lease)([[:space:]=]|$)' &&
           printf '%s' "$trimmed" | grep -qE '[[:space:]](\+)?([^[:space:]:]+:)?(refs/heads/)?(main|master)([[:space:]]|$)'; then
            deny "Blocked: never force-push main."
        fi
        if printf '%s' "$trimmed" | grep -qE '[[:space:]]\+([^[:space:]:]+:)?(refs/heads/)?(main|master)([[:space:]]|$)'; then
            deny "Blocked: never force-push main with a + refspec."
        fi
    fi

    # 3. Inside Antigravity cloud VMs with GH_TOKEN set, block bare `gh` (always 401).
    if [ -d "$marker" ] && [ -n "${GH_TOKEN:-}" ]; then
        if printf '%s' "$trimmed" | grep -qE '^([A-Za-z_][A-Za-z0-9_]*=[^[:space:]]*[[:space:]]+)*gh([[:space:]]|$)'; then
            if ! printf '%s' "$trimmed" | grep -qE '(^|[[:space:]])GH_TOKEN=([[:space:]]|$)'; then
                deny "Blocked in Antigravity VM: bare gh gets 401 while GH_TOKEN is set. Use 'env -u GH_TOKEN gh ...' for reads or .agents/skills/agy-github-ops/ (Bearer curl) for writes."
            fi
        fi
    fi

    # 4. Best-effort lint: flag heavy benchpress build/test/bench/perf runs omitting exclusive.sh.
    if printf '%s' "$trimmed" | grep -qE '(^|[[:space:]])ssh[[:space:]]+([^[:space:]]+@)?benchpress([[:space:]]|$)' &&
       printf '%s' "$trimmed" | grep -qE '(\./build\.sh|wf_gates|benchmark-|([^A-Za-z0-9_/-]|^)perf[[:space:]]|wf_bench)' &&
       ! printf '%s' "$trimmed" | grep -qE 'exclusive\.sh|wf_bench[[:space:]]+--sweep'; then
        deny "Blocked: every build, test, benchmark and perf run on benchpress must go through ~/buster-fast-bench/exclusive.sh (or wf_bench --sweep)."
    fi
done <<< "$segments"

allow
