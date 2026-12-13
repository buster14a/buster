---
name: Issue
about: Report an issue of any kind in kept/shared code (not only in a deleted path; see CONTRIBUTING.md).
title: ""
labels: ""
assignees: ""
---

## Classification (required)

Paths being deleted -- the direct path, Tier 0 and legacy Tier 1, and the
`c_check_*`/`c_checker*` and `c_tape*` legacy front ends -- are replaced by the
wavefront engine (#4961) and the new optimizer (#4336). An issue of any kind
(bug, enhancement, performance, cleanup, test or documentation) whose only
subject or fix is in one of those paths must not be filed: comment the evidence
on the relevant tracker instead
([CONTRIBUTING.md](https://github.com/buster14a/buster/blob/main/CONTRIBUTING.md#reporting-issues-in-paths-being-deleted)).

Confirm at least one before filing:

- [ ] It also concerns a kept path or shared code. Kept path / command:
- [ ] It blocks wavefront (#4961), the new optimizer (#4336 / `tier1_sweep.c`), or a deletion milestone:
- [ ] It is in driver, option or file handling before a path is selected:
- [ ] It is a blocker for deleting a path (retirement work itself, not an issue about the doomed code):

## Details

Compiler commit, exact command line, and the smallest input, measurement or
other evidence that shows the issue:

## Expected behavior

## Actual behavior

## Agent session (agent-authored issues only)

Follow AGENTS.md attribution: private session permalink or session ID (state
if no share URL is exposed) and the exact provider/model identifier. Human
reports delete this section.
