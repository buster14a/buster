# Google Antigravity setup

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md) and [GEMINI.md](../../GEMINI.md).
[Command index](README.md).

Antigravity automatically discovers workspace customizations under `.agents/`
(hooks in `.agents/hooks.json`, modular on-demand skills in
`.agents/skills/`).

## Lifecycle hooks (`.agents/hooks.json`)

- **`SessionStart` (`.agents/hooks/session-start.sh`):** forwards to
  `.githooks/enable-sign-off.sh` (with no `--maintainer-session` flag, so
  existing opt-ins are honored and consent is never fabricated for other
  contributors). Inside an Antigravity cloud VM (`/opt/antigravity` present),
  it also symlinks `~/llm-memory` to the sibling `../llm-memory` clone when
  attached, starts userspace `tailscaled --state=mem:` from `~/ts` when
  `TS_AUTHKEY` and static binaries are present, and injects startup status.
  Outside an Antigravity cloud VM it leaves host daemons alone and emits `{}`.
- **`PreToolUse` (`.agents/hooks/pre-tool-guard.sh`, matcher `run_command`):**
  a best-effort local safety lint (not a substitute for `exclusive.sh` or remote
  branch protection) that keeps quoted command arguments intact and exits `0`
  with `{"decision":"deny","reason":"..."}` (Antigravity fails open on non-zero
  hook exits) to catch:
  1. `git commit` / `merge` / `cherry-pick` with `--no-verify` (DCO bypass);
  2. force-pushing (`--force`, `-f`, `--force-with-lease`, or `+` refspec) to
     `main` or `master`;
  3. bare `gh` commands in an Antigravity cloud VM while `GH_TOKEN` is set
     (always 401; use `env -u GH_TOKEN gh` for reads or `agy-github-ops` for
     writes);
  4. heavy `benchpress` build, test, benchmark or `perf` SSH runs (including
     quoted multi-command SSH bodies) that omit `exclusive.sh` or
     `wf_bench --sweep`.
- **`Stop` (`.agents/hooks/session-stop.sh`):** inside an Antigravity cloud
  VM, triggers a background `env -u GH_TOKEN ~/llm-memory/bin/llm-memory sync`
  only when `llm-memory.branch` is configured, so local `main` is never
  committed to directly.

Exercise all hook and helper fixtures (including mocked-API tests for
`api-push.sh`, `api-post.sh` and `score-decisions.sh`) locally and in the
`Measurement storage policy` CI job:

```sh
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing .agents/hooks/test-antigravity-hooks.c -o /tmp/test-antigravity-hooks && /tmp/test-antigravity-hooks
```

## Modular skills (`.agents/skills/`)

Each skill loads on demand and is also invocable as `/<skill-name>`:

| Skill | Entry point | Purpose |
| --- | --- | --- |
| `gate-9700x` | `.agents/skills/gate-9700x/SKILL.md` | Timed `wf_bench --sweep` 1% gate on `benchpress` |
| `agy-github-ops` | `.agents/skills/agy-github-ops/SKILL.md` | Bearer `$GH_TOKEN` Git Data API pushes (`api-push.sh`) and attributed PR/comment/review posts (`api-post.sh`) |
| `pr-land-and-requeue` | `.agents/skills/pr-land-and-requeue/SKILL.md` | Conflict checks, unfiltered review checks, DCO audit and merge-queue enqueue/re-queue |
| `pr-review-neon` | `.agents/skills/pr-review-neon/SKILL.md` | 3-pass wrong-code / Zen 5 perf / tests build-and-break review posted to GitHub |
| `github-handoff` | `.agents/skills/github-handoff/SKILL.md` | Durable PR/issue handoff, claim release, `benchpress` cleanup and `llm-memory` sync |
| `triage-decision` | `.agents/skills/triage-decision/SKILL.md` | Zero-output-cost `gemini-decision-2` PR review routing and issue triage (`score-decisions.sh`) |

## Model routing and recurring `/automation` recipes

- **Model routing:** pair **Orchestrator (`Gemini Neon High` planner + `Gemini Helium High` executor)** for contained fixes, kernels, ports and conflict resolution; use **`Gemini Neon Extra` (`xhigh`)** for hot-path/codegen PR reviews; keep routine scripts and automation jobs on **`Gemini Helium`** or **`Gemini Neon Medium`**.
- **Context hygiene:** chain `/plan /grill-me` before medium/large changes, use `/btw` for read-only side lookups without polluting context, `/learn` to capture recurring corrections, `/boost` for stubborn single-bug debugging, and `/schedule` for in-session `wf_bench --sweep` check-ins. Respect the `no-subagents` standing rule for local C builds; reserve `/swarm` for explicitly requested read-only audits.
- **Recurring `/automation` prompts (start read-only in the Automations tab):**
  - *Weekday 08:30 `Europe/Madrid`:* scan open PRs in `buster14a/buster` via `env -u GH_TOKEN gh` and group merge-queue drops, `main` conflicts, green+reviewed PRs ready to enqueue, unreviewed green PRs, and hot-path PRs needing Neon review.
  - *Daily 19:00 `Europe/Madrid`:* list claimed issues with >24 h inactivity and open PRs with pending 9700X measurements.
  - *Sunday 10:00 `Europe/Madrid`:* audit `llm-memory` duplicates, `AGENTS.md` size headroom (< 24,000 bytes), and `buster-performance` size-limit checks.
