# DCO sign-off tooling

`tools/dco/dco.c` sits beside the Git hooks in `.githooks/`. It needs no
compiler build:

```sh
cc -O2 -o build/dco tools/dco/dco.c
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
