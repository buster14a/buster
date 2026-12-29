# Second round on the lowering of function bodies

**Where we stand** (9700X, over A): sqlite3.c 1.135, shell.c 1.165, raddbg 1.075, radbin 1.13, lnk 1.145. Each has to reach 1.25 at least, so these five rows are what the whole work is short of.
Lowering and declarations are 49% of sqlite3.c's user cycles, 42% of shell.c's, 43% of lnk's, 40% of raddbg's and 36% of radbin's (`profile-9700x/functions-*.txt`, of today's head, with mispredictions, L1I misses and loads
beyond L2 by function; `mispredictions-model-sqlite3.txt` and `-lnk.txt` name the source line of each mispredicted branch).

**Goal.** 5% fewer user cycles on sqlite3.c and 4% on the RAD units, from `lower_walk_body.c`, `lower_walk_expr.c`, `lower.c`, `lower_decl_phrase.c` and what they call. Objects and messages stay the same.

**Prices** (fitted on 578 timed cells): 0.235 cycles an instruction, 29.4 a misprediction, 10.5 an L1I miss. The L1I misses are a fifth of the RAD units' time: half of them are in 53 KB of code, and each percent of code that the warm
paths don't need takes 1.5% of the misses away. So shorter warm code counts as much as fewer instructions, and a new special case has to pay for its bytes.

**What the numbers show**

1. The statement dispatch in `wf_lower_function_body_fast` has 70,000 of sqlite3.c's 467,000 mispredictions (2.0 M of 43 M cycles): `k == IDENT` 33,000, then `if`/`return` 9,400, `(` 8,400, and so on. A statement that is none of the first kinds
   mispredicts two or three times. One decision instead of a chain is worth at most 15,000 to 20,000 of them. "Threaded dispatch" lost in older work: a jump that waits for a long chain costs more than it saves. The class of the next statement is one load
   from a table by its first token; what the statement needs is known long before (`next_semi`, `match`).
2. The start of an operand in `wf_eval_expr` takes three decisions: name or number (13,000), is a `(` behind it (11,600), does a postfix operator follow (23,000). The pair of the token and the next one answers all three.
3. `wf_stmt_local_decl_impl_warm` is 2.05% of sqlite3.c, 1.96% of lnk, 1.6% of raddbg. Most are `T x;`, `T *p = e;`, `T a, b;` with a known type.
4. Direct calls: `wf_eval_direct_call_hot`, `wf_call_load_args_warm`, `wf_call_plain_values_warm`, `wf_eval_call_1nl_pm`: 4.9% of sqlite3.c. `wf_eval_call_reg_warm`, `wf_emit_call_full_cold` 1.9% of lnk and 1.8% of raddbg.
5. What every function costs whatever it holds: `wf_lower_function`, `wf_scan_addr_taken`, `wf_scan_addr_names_warm`, `wf_finish_func_sym_cold`, `wf_scan_locals…`: 2.3% of sqlite3.c. Can the scans share one pass, or the structure pass answer them?
6. Checks for what is absent: `wf_check_half_float*`, `wf_check_stored_protos` (new in main, 325,000 instructions on lnk), `wf_note_fn_target_cold`, `wf_scope_of_token_cold` (new in main, 1.2 M instructions on raddbg). A look at the
   program's features at the start of a function should decide them all.
7. Look for helpers that are inlined in many warm places (emitting a load or a store, taking a register, binding a value) and are large: one copy that is called can be better than twenty.

These are my guesses from the numbers. If you see something better, do it. Rejected before (don't repeat without a new mechanism): statement templates, columns for the lowering, sorting statements by shape, several tokens at once by one jump,
masks for a call's arguments (`rejected/call-list-one-question.patch.xz`), `((void)(0));` as one token, a declaration's head by masks.

**How.** Merge the lead's head first (`claude/ecstatic-newton-c7koz0`; main `3ee23462` is in it, build `B` from that commit for the comparisons). Own branch `wf0c-next/opus-lowering2`. Measure the bound of a step before you build it, keep what
saves by the three prices on at least three of the five units and loses on none, and push each step as a commit of its own, with its counts in the message. Tell the lead after each step that brings 0.5% or more: it is merged and timed at once.
Before the end: `run.sh objects` and `units`, the expression, call and declaration fuzzers with 20,000 programs each, the gates self, ctest, sqlite, lua, musl, rad, opt, cxx, san and msan.
