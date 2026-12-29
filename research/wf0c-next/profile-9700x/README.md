# What the 9700X says (29 December, 10:50 UTC)

Samples of `dd730a9f`'s tree without the layout and with line numbers, 2 seconds a row, by `perf record` on one pinned core: user cycles every 100,003, and by address mispredicted branches,
loads that a store could not forward to (`stli`), L1I tag misses and loads that L2 did not have. `functions-ROW.txt` has all of them by function, the other files by source line of the function itself.
Counts are a compile of the whole row; for the rows with a process a file they are about half of the real ones, so read their shares.

What it corrects in the model of 0.19 cycles an instruction and 43 a misprediction:

- The model puts too much on walks that the processor predicts well. Bodies are 35% of sqlite3.c's user cycles, not 43%, and 28% of shell.c's, not 35%; `wf_eval_expr` is 12%, not 17%.
- It misses what waits for memory or for a chain. `wf_late_define` had 13% of a musl file's cycles against 8% in the model: three tables were asked for each name, all lines that came from L3.
- A misprediction is sampled at the first instruction behind the branch, often in the next function (`wf_call_load_args_warm` has those of the loop in front of its call).
- Two changes that saved 10,000 mispredictions of a Lua batch in the model (four blocks at once in the skip and in the search for a comment's end) were 0.2 to 0.8% slower on the 9700X.
