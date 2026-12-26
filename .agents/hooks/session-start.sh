#!/usr/bin/env bash
# Antigravity SessionStart hook for buster (docs/commands/antigravity.md).
#
# Runs once per conversation start. Outside an Antigravity cloud VM (detected by
# BUSTER_AGY_MARKER, default /opt/antigravity), it only forwards to
# .githooks/enable-sign-off.sh (with no --maintainer-session flag, so existing
# opt-ins are honored and no consent is fabricated) and emits `{}`.
#
# Inside an Antigravity cloud VM it also:
#   - links $HOME/llm-memory to the sibling ../llm-memory clone when attached;
#   - starts userspace tailscaled (--state=mem:) from $HOME/ts when TS_AUTHKEY
#     and static binaries are present and the daemon is not already running;
#   - emits strict Antigravity SessionStart protojson with environment status.

set -euo pipefail
cat > /dev/null

repo_root=$(cd "$(dirname "$0")/../.." && pwd)
marker=${BUSTER_AGY_MARKER:-/opt/antigravity}
home_dir=${BUSTER_LLM_MEMORY_HOME:-$HOME}
ts_dir=${BUSTER_AGY_TS_DIR:-$home_dir/ts}
ts_log_dir=${BUSTER_AGY_LOG_DIR:-/tmp}

# Honor an existing DCO opt-in without fabricating consent for other contributors.
if [ -f "$repo_root/.githooks/enable-sign-off.sh" ]; then
    (cd "$repo_root" && sh .githooks/enable-sign-off.sh) > /dev/null 2>&1 || true
fi

if [ ! -d "$marker" ]; then
    printf '{}\n'
    exit 0
fi

memory_path="$home_dir/llm-memory"
sibling_memory="$(dirname "$repo_root")/llm-memory"
memory_status="not attached"

if [ ! -e "$memory_path" ] && [ -x "$sibling_memory/bin/llm-memory" ] &&
   git -C "$sibling_memory" rev-parse -q --verify HEAD > /dev/null 2>&1; then
    ln -s "$sibling_memory" "$memory_path" 2> /dev/null || true
fi

if [ -x "$memory_path/bin/llm-memory" ]; then
    memory_status="ready at $memory_path/projects/buster-fast/MEMORY.md"
fi

ts_status="not installed"
if [ -n "${TS_AUTHKEY:-}" ] && [ -x "$ts_dir/tailscaled" ] && [ -x "$ts_dir/tailscale" ]; then
    sock="$ts_dir/tailscaled.sock"
    if "$ts_dir/tailscale" --socket="$sock" status > /dev/null 2>&1; then
        ts_status="running ($sock)"
    else
        mkdir -p "$ts_dir/state" "$ts_log_dir"
        if [ "${BUSTER_AGY_FOREGROUND:-0}" = 1 ]; then
            "$ts_dir/tailscaled" --tun=userspace-networking --socket="$sock" \
                --state=mem: --statedir="$ts_dir/state" \
                > "$ts_log_dir/agy-tailscaled.log" 2>&1 &
            for _ in 1 2 3 4 5 6 7 8 9 10; do
                [ -S "$sock" ] && break
                sleep 0.1
            done
            "$ts_dir/tailscale" --socket="$sock" up --authkey="$TS_AUTHKEY" --ssh=false \
                > "$ts_log_dir/agy-tailscale-up.log" 2>&1 || true
            ts_status="started ($sock)"
        else
            setsid -f "$ts_dir/tailscaled" --tun=userspace-networking --socket="$sock" \
                --state=mem: --statedir="$ts_dir/state" \
                > "$ts_log_dir/agy-tailscaled.log" 2>&1 < /dev/null
            setsid -f bash -c '
                for _ in $(seq 20); do [ -S "$1" ] && break; sleep 0.25; done
                timeout 60 "$2" --socket="$1" up --authkey="$TS_AUTHKEY" --ssh=false
            ' _ "$sock" "$ts_dir/tailscale" \
                > "$ts_log_dir/agy-tailscale-up.log" 2>&1 < /dev/null
            ts_status="starting ($sock)"
        fi
    fi
elif [ -n "${TS_AUTHKEY:-}" ]; then
    ts_status="TS_AUTHKEY set; install static tailscale in $ts_dir to reach benchpress"
fi

msg="Antigravity cloud VM bootstrap: llm-memory $memory_status; tailnet $ts_status. Use env -u GH_TOKEN gh for GitHub reads and .agents/skills/agy-github-ops/ for Bearer API writes/pushes."

if command -v jq > /dev/null 2>&1; then
    jq -cn --arg m "$msg" '{injectSteps:[{systemMessage:{systemMessage:$m}}]}'
else
    printf '{"injectSteps":[{"systemMessage":{"systemMessage":"Antigravity cloud VM bootstrap active."}}]}\n'
fi
exit 0
