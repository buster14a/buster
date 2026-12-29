# The series of clean commits

This cuts the difference between main (`base` in `series.json`) and the work's head (`head`) into the commits that go to main.

- `series.json`: base, head, and the commits in their order.
- `map.tsv`: every region that differs, and from which commit on it has which text. A region is a function, a table, a declaration, a
  preprocessor line or a member of a large structure (`chunks.py`); a file that isn't C is one region.
- `bridges/COMMIT/FILE.bridge`: the texts that neither base nor head has, where two parts of the work changed one region.
- `hunks.tsv`: guides and tables that several commits write lines of are divided by these rules (`hunks.py` shows the result).
- `messages/COMMIT.txt`, `trailers.txt`: the commit messages. `wrap.py` wraps them.
- `cut.py`: builds a commit's tree from the map, takes edits back into it, and writes the commits. `cut.py help` lists its commands.
- `sizes.py`: files and lines of each commit.
- `seed.py`, `wip.txt`, `wd.py`: made the first map from the history: which WIP commit belongs to which part.

**On a newer head**: `cut.py rebase HEAD` takes over what changed in known regions, merges the bridges and prints each region that the map doesn't
know (`UNKNOWN`) or can't merge (`CONFLICT`). It gives each changed region to the last commit that has it: look at guides and tables with `hunks.py`. `cut.py set ID PATTERN` gives a region to a commit. `cut.py check` has to say `0 unknown, 0 wrong`; then
`cut.py commit WORKTREE` writes the series, whose last tree is the head's without `research/`.
**On a newer main**: merge it into the head first, then `cut.py rebase HEAD MAIN`, with the MAIN that the head has. Main's changes go into the bridges.
What the merge itself resolved is in no WIP commit: `lost.py` lists the lines of that kind which a bridge doesn't have.

Two more checks, whose lists should be short and explained: `back.py` finds lines that a commit adds and a later one drops though the head has them,
and `own.py` lines of a WIP commit that aren't there yet at its own part.

`verify.sh` checks each commit in full, once for each tree. `cg.sh` adds the call graph check and a linked x86-64-v3 build. `named.py` finds what a message names
and its commit doesn't have. What a message says of main has to be tried on the main that the series stands on: run the last state's `wf_gates` with main's drivers.

## The commits

| | commit | what | where a bridge was needed |
|---|---|---|---|
| 1 | `isa` | operations of the vector layer | |
| | `dead` | five functions without callers, in main too | |
| 2 | `fix` | two mistakes of main | main's reader of conditions gets the fix that the new one has |
| 3 | `cr` | carriage returns | wf_handle_directive and wf_lex_tile in main's form |
| 4 | `mem` | one memory plan | the tables without waiting #defines and with what plans of macros had; wf_engine_init_ex, wf_engine_reset_warm |
| 5 | `io` | process start, options, output | |
| 6 | `inc` | the include search | |
| 7 | `name` | names | the interner without the filter of names met, which belongs to waiting #defines |
| 8 | `cond` | conditions, directives, the skip | wf_handle_directive without waiting #defines |
| 9 | `text` | a macro's text is read by vectors | wf_pp_parse_macro_body_cold with main's cache of texts |
| 10 | `mac` | plans and plain calls | the replay pool: a kept macro's number has a column of its own until `bat` has one row for each identifier |
| 11 | `bat` | headers in batches | |
| 12 | `late` | #defines that wait in a small file. Behind `mac`, since it uses its reader of #define lines | |
| 13 | `walk` | the expression walk | the section macros in main's form until `lay` |
| 14 | `low` | calls, constants, types, literals | wf_emit_referenced_inlines_cold with main's hash table |
| 15 | `half` | half precision by number | |
| 16 | `decl` | declarations | |
| 17 | `line` | the line of an error | |
| 18 | `lay` | the layout of the code | |

The guides, the module table and the call graph's list go with the commits that change what they say.
