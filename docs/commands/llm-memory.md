# Agent memory in cloud sessions

Agents keep what they learn about this project in the organization's private
`buster14a/llm-memory` repository, under `projects/buster-fast/` (AGENTS.md,
"Agent memory"). It lives in buster14a, not the owner's account, so that agents
whose tokens reach only this organization (Antigravity, cloud sessions) can use
it; it holds project knowledge only, and the owner's personal memory stays in
a separate repository. On the owner's computers a clone at `~/llm-memory`, a symlink
from Claude Code's memory folder and a sync timer keep it current. Claude Code's
and Codex's (ChatGPT's) cloud containers start empty and are discarded, so
`.claude/hooks/llm-memory.sh`, run by `.claude/settings.json` and
`.codex/hooks.json`, sets the same thing up in each cloud session. It acts only
in Claude Code's cloud (`CLAUDE_CODE_REMOTE=true`) or Codex's, whose
environment already sets `BUSTER_TAILNET_DISPOSABLE=1` to join the tailnet
([benchpress](benchpress.md)), and does nothing elsewhere.

- **SessionStart (`start`):** makes `~/llm-memory` a clone, then, in Claude
  Code, runs `llm-memory link` so that `~/.claude/projects/<checkout>/memory`
  points at `~/llm-memory/projects/buster-fast/`. In Claude Code, a clone that
  `add_repo` made beside the checkout (`/home/user/llm-memory`) is linked to
  `~/llm-memory`; otherwise the hook clones the repository itself, which works
  only where the session already has it attached (Claude Code) or the
  container's credentials reach it (Codex). In Claude Code it then puts the
  clone on this checkout's `claude/…` session branch, the only branch the
  session may push to: GitHub's copy of it if an earlier container pushed one,
  else `main`. It sets `git config llm-memory.branch` to that branch and
  deepens a shallow clone, since the index orders notes by when Git first saw
  them. A clone with commits `main` lacks keeps them on the session branch.
- **Stop (`stop`):** runs `llm-memory sync` in the background after every turn,
  logging to `~/.local/state/llm-memory/cloud-sync.log`. Its lock makes
  overlapping runs no-ops, and a failed push waits for the next turn's. A
  Claude Code commit names the session. `llm-memory sync` doesn't copy
  `~/.codex/memories`: Codex's automatic memories mix project and personal
  material, so they stay out of the organization's repository.

## Saving memories and the index

A memory is one note file with `name`/`description`/`metadata.type`
frontmatter. `MEMORY.md`, the index Claude Code loads, is generated from the
notes by `llm-memory index` (run by `sync` and `link`) and isn't tracked in
Git, so two sessions that each save a memory touch different files and their
pushes never conflict. A line an agent adds or changes in `MEMORY.md`
moves into the frontmatter of the note it links first (`metadata.index`) at the
next sync. The index lists pinned notes (`metadata.pinned: true`, the owner's
standing rules) first, then the other `feedback` and `user` notes, then the
newest. Claude Code loads only its first 200 lines or 25 KB, so a cut
line marks where that ends; the older notes follow it, and agents grep the
folder for them. `~/llm-memory/AGENTS.md` has the full rules.

## Choosing a model

Three notes in `~/llm-memory/projects/buster-fast/` say which model and
reasoning effort suits which kind of work on this repository:

- `model-picks-for-buster-work.md`: the picks for design, planning,
  implementation, tuning, algorithm research and review. Start here.
- `model-selection-report.md`: the evidence and costs behind them, how to
  review plans and pull requests, context size, and the limits of the data.
- `model-selection-benchmarks.md`: the benchmark scores by model and effort.

They are dated recommendations from public benchmarks, none of which tests CPU
SIMD or Zen 5 tuning; a comparison on the 9700X decides what is faster. Check
the date before relying on them. They don't permit an agent to start review
agents or to change a session's model unasked. When the picks change, update
the notes, not this section.

## Syncing from a cloud session

With `llm-memory.branch` set, sync never commits to local `main`, so it can't
diverge from GitHub's. Each run:

1. commits the session's changes on its branch;
2. keeps the commits GitHub's copy of the branch holds, if an older sync
   pushed one;
3. rebases onto GitHub's `main`;
4. pushes straight to `main`, fetching, rebasing and retrying if another
   computer pushed first.

The owner wants memories on `main` without merging anything by hand, so sync
opens no pull request, and neither should you; save, then sync. If the hook
says it couldn't move the clone, check out the session branch in
`~/llm-memory` and set the config it names.

## Sessions that start beside the checkout

A Claude Code cloud session with several repositories (the owner's `buster`
environment attaches this one, `buster14a/llm-memory` and
`buster14a/buster-performance`) starts in the folder holding the checkouts,
`/home/user`, not in `/home/user/buster`. Claude Code reads
`.claude/settings.json` only from the folder it starts in, so there none of
this checkout's hooks run: the tailnet, sign-off and memory are all left
unset, and Claude Code's memory folder is the one keyed by `/home/user`.

The environment's setup script therefore writes user settings,
`~/.claude/settings.json`, whose SessionStart and Stop hooks run
`.claude/hooks/parent-folder.sh start` and `stop`. That script acts only when
`$CLAUDE_PROJECT_DIR` is the checkout's parent, so a session that starts in
the checkout doesn't run the hooks twice. It runs the hooks that
`.claude/settings.json` lists, and `llm-memory.sh start` links the parent's
memory folder as well as the checkout's. In an environment without that setup,
or a container built before it, run it by hand from the parent:

```bash
CLAUDE_PROJECT_DIR=$PWD buster/.claude/hooks/parent-folder.sh start
```

The Stop hook doesn't run there either, so sync after saving a memory, as
AGENTS.md asks of other agents: `~/llm-memory/bin/llm-memory sync`. It commits
on the session branch the start hook set, rebases onto `main`, and pushes
straight to `main`.

## When the repository isn't attached

A cloud session's git proxy serves only the repositories attached to that
session, and the Default environment attaches none besides this one. The hook
then says so in the session's context. The agent attaches it with the `add_repo`
tool (`buster14a/llm-memory`, `access: push`), lets `add_repo`'s clone finish,
and runs:

```bash
bash .claude/hooks/llm-memory.sh start
```

Memories Claude saved before then are in a plain folder; `llm-memory link`
moves it aside and merges it into the clone.

## Auto memory

Claude Code turns auto memory off in cloud sessions unless the environment
asks for it. The owner's cloud environment sets the non-secret variable
`CLAUDE_CODE_DISABLE_AUTO_MEMORY=0`, which turns it on with the usual folder,
the one the hook links. Without it the hook says so, and agents read
`MEMORY.md` and save memories by hand, as AGENTS.md asks of other agents. The
variable is read when Claude Code starts, so a change applies from the next
session.

## Codex (ChatGPT) cloud

The hook adds no variable of its own. It clones with the credentials Codex's
container already has: Git's own, else the environment's `GH_TOKEN` or
`GITHUB_TOKEN`. A token is read from the environment by the clone's credential
helper whenever Git asks, so it is never written to disk. Whichever credential
it is must be able to read and push `buster14a/llm-memory`, and the agent's
internet access must allow `github.com`. Codex removes secrets after the setup
script, so a token the Stop hook pushes with has to be an environment variable.

Codex has no Claude-style auto memory, so its agents read
`~/llm-memory/projects/buster-fast/MEMORY.md` and save there by hand, as
AGENTS.md says; the hook's Stop run commits and pushes what they save, as
`Codex <noreply@openai.com>` where the container has no Git identity. If the
clone fails, the hook says so in the session's context.

To try the hook without touching `$HOME`, set `BUSTER_LLM_MEMORY_HOME` to a
scratch directory and `CLAUDE_CODE_REMOTE=true` or `BUSTER_TAILNET_DISPOSABLE=1`.
