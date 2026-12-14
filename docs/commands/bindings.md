# bindings

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Scoped binding kernels

`test-environments [--seed N]` checks the immutable file-scope position index,
tag-completion positions and parser-role body ranges, including
guarded tails and queries on 1, 2, 3 and 8 lanes. `benchmark-environments`
measures the synthetic index/query handoff and completeness checks; use
`--only full-vector [--after-scalar 100]` for its vector states, under the
9700X's per-run lock and pinned to CPU 2.
[docs/c-environments.md](../../docs/c-environments.md) records the API and boundaries.
