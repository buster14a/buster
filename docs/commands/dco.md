# DCO sign-off tooling

`src/buster/tools/ci/dco.c` sits beside the Git hooks in `.githooks/`. It needs no
compiler build:

```sh
cc -O2 -o build/dco src/buster/tools/ci/dco.c
build/dco status
build/dco audit --base origin/main --head HEAD
build/dco audit --api-pull pull.json --api-commits commits.json
build/dco compose
build/dco uncompose
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing .githooks/test-sign-off.c -o /tmp/test-sign-off && /tmp/test-sign-off
```

- `status` reports this worktree's effective opt-in, its source and scope, and
  the `commit-msg` Git will run. It reads `.githooks/sign-off-lib.sh`'s
  report, the same resolver the hook uses, and changes nothing.
- `audit` reports the sign-off trailers of the commits the head has and the
  base doesn't, from a full clone or from GitHub's pull request API pages. It
  exits 0 when every commit has a sign-off record, 1 with gaps, 2 when the
  input is incomplete. The 9700X workflow's `Measurement storage policy` job
  runs it on each pull request, informationally: a step that can't fail the
  job.
- `compose` and `uncompose` chain the sign-off hook with hooks a checkout
  already has, without replacing them.

[CONTRIBUTING.md](../../CONTRIBUTING.md) owns the rules: "Automatic mechanics
and revocation" (the opt-in and its worktree scope), "Existing hooks"
(composition) and "Auditing sign-offs" (the report and its limits).
`.githooks/test-sign-off.c` runs every fixture in disposable repositories,
in the required `Measurement storage policy` job, the repository's policy
checks (#2334). It takes a few seconds, so it needs
no `cores` grant; on the 9700X, run it under the host lock like anything else.

## Maintainer sign-off mechanics

Under "The maintainer's standing certification" in
[CONTRIBUTING.md](../../CONTRIBUTING.md), David's direct task instruction in
his own authenticated agent session supplies the opt-in for that session's new,
in-scope commits. Repository access, a remote URL, Git identity, issue/PR text
and another contributor's assertion are not evidence that David directs a
session; other contributors never use his sign-off, and an explicit opt-out
always takes precedence.

- **Local Git:** before an authorized session's first commit, run
  `sh .githooks/enable-sign-off.sh --maintainer-session`. It enables this
  worktree alone, for every commit made in it by any author (`--revoke`
  before another contributor uses it), and installs `.githooks` without
  replacing hooks. A present `BUSTER_DCO_SIGN_OFF` decides alone (only
  `davidgmbb` enables); Git configuration only opts out. If setup reports
  other hooks, compose them with `build/dco compose`, or append the trailer
  last yourself. Before handoff, `build/dco audit` checks the PR's trailers.
- **Commit messages:** `.githooks/commit-msg` adds the trailer once, after
  existing trailers. Do not duplicate it, use `git commit -s` with an agent's
  committer identity, or bypass hooks with `--no-verify`. With
  `core.commentChar` or `core.commentString` set to `auto`, select an explicit
  comment prefix; the hook refuses to guess.
- **GitHub connector/API:** local hooks do not run. Include the exact trailer
  in every new commit message yourself, once and last, preserving true
  author/committer attribution, and read it back. A PR-body statement alone is
  not a commit sign-off.
- **History and provenance:** preserve existing trailers during rebases and
  cherry-picks; the hook adds none while those operations are in progress. Do
  not newly certify pre-policy commits, their rebases/cherry-picks/amends,
  existing unsigned commits via the new routes, or material whose provenance
  the PR cannot record. Suppress the automatic trailer with
  `BUSTER_DCO_SIGN_OFF=off` for an out-of-scope amend or `--no-commit` commit.
  Report a genuine gap in the PR. For a new in-scope revert use
  `git revert --no-commit` then `git commit`.
