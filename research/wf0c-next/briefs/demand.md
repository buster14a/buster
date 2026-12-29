# Headers on demand at half the price

**Where we stand** (9700X, over A): the batches of c-testsuite 1.25, Lua 1.48 to 1.50, musl 1.49 to 1.52.

**The target.** In a batch the machinery that keeps headers and reads their declarations on demand (`demand.c`, and the recording and replay in `pp.c`: all `wf_dm_*`, `wf_hdr_*`) costs 17.6% of Lua's user cycles (4.6 M), 20.9% of musl's
(15.9 M, 12,000 a file) and 12.9% of c-testsuite's (1.0 M). `profile-9700x/functions-lua33.txt`, `-musl1336.txt` and `-ctest220.txt` have them by function, from today's head on the 9700X. The largest: `wf_dm_holds` 2.4 / 2.2%, `wf_dm_fill_cold`
1.6 / 2.5%, `wf_dm_walk_cold` 1.4 / 0.9%, `wf_dm_take_seg` 0.9 / 1.3%, `wf_dm_enter_cold` 0.6 / 1.3%, `wf_dm_relate_cold` 0.9 / 0.8%, `wf_dm_apply_macs_cold` 0.6 / 0.8%, `wf_dm_redefines_cold` 0 / 0.8%, `wf_dm_edge_keep_cold` 0 / 0.7%,
`wf_hdr_rec_plain_cold` 0.8 / 0.5% (c-testsuite 1.2%).

**Goal.** Half of that: 8% of the user cycles of Lua's batch, 10% of musl's, 6% of c-testsuite's. Objects, messages and exit codes stay the same, in random batches and orders too.

**Prices**: 0.235 cycles an instruction, 29.4 a misprediction, 10.5 an L1I miss.

**Questions to start with**

1. How often is each question asked again with the same answer? For a musl file most headers, their segments and the macros they depend on are those of the file before. What must be looked at again for a unit, and what could be answered for a
   whole header, or for a whole context of headers, by one comparison (a version, a counter of changes, a hash of the state that decides)?
2. Which of it is per name, per macro or per item, and could be a bitmap operation over 64 or 512 at once?
3. What is done for a file that needs nothing of a header?
4. The functions marked cold are compiled for size, and they are hot here.
5. Recording: which headers are recorded in a batch and never replayed?

If a different design does the same with less, build that. Contracts to keep: the ones in `docs/commands/wavefront-throughput.md` and `-preprocessor.md` on headers in batches, and those of #6795, #6776, #6712, #6786 and #6858.

**How.** Merge the lead's head first (`claude/ecstatic-newton-c7koz0`). Own branch `wf0c-next/opus-demand`. Count what each question costs and how often its answer changes before you build. Push each step as a commit of its own with its counts in the
message, and tell the lead after each step that brings 1% on one of the three batches. Checks: `batchfuzz.py`, `condbatch.py` and `deffuzz.py` with batches; plant a fault or two to see that they find them; the gates self, ctest, lua, musl,
libraries, skip, objcheck, san, msan and tsan.
