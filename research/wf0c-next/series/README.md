# The series of clean commits

This cuts the difference between main (`base` in `series.json`) and the work's head (`head`) into the commits that go to main.

- `series.json`: base, head, and the commits in their order.
- `map.tsv`: every region that differs, and from which commit on it has which text. A region is a function, a table, a declaration, a
  preprocessor line or a member of a large structure (`chunks.py`); a file that isn't C is one region.
- `bridges/COMMIT/FILE.bridge`: the texts that neither base nor head has, where two parts of the work changed one region.
- `messages/COMMIT.txt`, `trailers.txt`: the commit messages.
- `cut.py`: builds a commit's tree from the map, takes edits back into it, and writes the commits. `cut.py help` lists its commands.
- `seed.py`, `wip.txt`, `wd.py`: made the first map from the history: which WIP commit belongs to which part.

**On a newer head**: `cut.py rebase HEAD` takes over what changed in known regions, merges the bridges and prints each region that the map doesn't
know (`UNKNOWN`) or can't merge (`CONFLICT`). `cut.py set ID PATTERN` gives a region to a commit. `cut.py check` has to say `0 unknown, 0 wrong`; then
`cut.py commit WORKTREE` writes the series, whose last tree is the head's without `research/`.
**On a newer main**: merge it into the head first, change `base`, and run `check`.

## The plan

| | commit | regions | what is hard |
|---|---|---|---|
| 1 | `isa`: operations of the vector layer | isa.h, tests/isa.c, layer.tsv | |
| 2 | `fix`: mistakes of main | wf_try_eval_if_flat, wf_line_has_unclosed_bc_slow, wf_pp_push_cached_hdr_cold | main's evaluator gets the fix that the new one has; two have no fixture in the head |
| 3 | `cr`: carriage returns | lex.c, line counts in pp.c and cli_diagnostic.c | wf_handle_directive in main's form |
| 4 | `mem`: one memory plan | memory.c, tables.c, engine.h, unit.c, cc.c, the stack, growing in all files | unit.c and the tables without what comes later |
| 5 | `io`: process start, options, output | cc_start.c, cli.c, encode.c's tables | |
| 6 | `inc`: the include search | pp.c | |
| 7 | `name`: names | intern.c, predefs.h | the interner without the filter of names met, which belongs to waiting #defines |
| 8 | `cond`: conditions, directives, the skip | lex.c | |
| 9 | `mac`: macro texts, plans, plain calls | pp.c | moves as a whole |
| 10 | `bat`: headers in batches | demand.c, the replay pool | the pool shares its layout with what `mac` takes out |
| 11 | `late`: #defines that wait in a small file | intern.c, lex.c, unit.c | behind `mac`, since it uses its reader of #define lines |
| 12 | `walk`: the expression walk | lower.c, lower_walk_expr.c | |
| 13 | `low`: calls, constants, literals, sizeof | lower.c, constant.c | |
| 14 | `half`: half precision asked by number | engine.h, lower.c, type.c | |
| 15 | `decl`: declarations | lower_items.c, lower_decl_phrase.c, lower.c | |
| 16 | `lay`: the layout of the code | cc.layout, cc.order, cc.ld, layout.c, drivers.flags, section macros | |

The guides, the module table and the call graph's list go with the parts that change them.
