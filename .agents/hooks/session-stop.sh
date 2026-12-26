#!/usr/bin/env bash
# Antigravity Stop hook for buster (docs/commands/antigravity.md).
#
# Inside an Antigravity cloud VM, syncs $HOME/llm-memory in the background when
# llm-memory.branch is configured so local main is never committed to directly.
# Always emits {"decision":"allow"} and exits 0.

set -euo pipefail
cat > /dev/null

marker=${BUSTER_AGY_MARKER:-/opt/antigravity}
home_dir=${BUSTER_LLM_MEMORY_HOME:-$HOME}
memory="$home_dir/llm-memory"
state=${BUSTER_AGY_STATE_DIR:-$home_dir/.local/state/llm-memory}

if [ -d "$marker" ] && [ -x "$memory/bin/llm-memory" ]; then
    branch=$(git -C "$memory" config --get llm-memory.branch 2> /dev/null || true)
    if [ -n "$branch" ]; then
        mkdir -p "$state"
        if [ "${BUSTER_AGY_FOREGROUND:-0}" = 1 ]; then
            env -u GH_TOKEN HOME="$home_dir" timeout 90 "$memory/bin/llm-memory" sync \
                >> "$state/agy-sync.log" 2>&1 < /dev/null || true
        else
            setsid -f env -u GH_TOKEN HOME="$home_dir" timeout 90 "$memory/bin/llm-memory" sync \
                >> "$state/agy-sync.log" 2>&1 < /dev/null
        fi
    fi
fi

printf '{"decision":"allow"}\n'
exit 0
