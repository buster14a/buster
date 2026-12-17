---
name: Issue
about: Report an issue in kept code or the wavefront engine (see CONTRIBUTING.md).
title: ""
labels: ""
assignees: ""
---

## Classification (required)

The C compile path -- the tape path, the full pipeline and legacy front ends,
Tier 0, all of Tier 1, the IR middle-end and the C front end -- was deleted
from `main` in #5156; the C compiler is the wavefront engine (#4961,
`src/buster/compiler/c_wavefront*.c`). An issue of any kind (bug, enhancement, performance,
cleanup, test or documentation) whose only subject is that deleted code must
not be filed: comment evidence that bears on wavefront on #4961 instead
([CONTRIBUTING.md](https://github.com/buster14a/buster/blob/main/CONTRIBUTING.md#reporting-issues-in-paths-being-deleted)).

Confirm at least one before filing:

- [ ] It concerns kept code (the encoder, semantics, target tables, disassembler, assembler, object writer, linkers, executable writer, lanes, tools or CI). Kept path / command:
- [ ] It concerns the wavefront engine (#4961):

## Details

Compiler commit, exact command line, and the smallest input, measurement or
other evidence that shows the issue:

## Expected behavior

## Actual behavior

## Agent session (agent-authored issues only)

Follow AGENTS.md attribution: private session permalink or session ID (state
if no share URL is exposed) and the exact provider/model identifier. Human
reports delete this section.
