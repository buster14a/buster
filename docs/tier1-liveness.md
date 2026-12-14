# Tier 1's plan checks (formerly selected-use liveness)

`tier1_liveness.c` once built the straight-line consumer's allocation input from
the selector's effective uses (#143): dense cross-block values, the dataflow
fixpoint over them and physical-order intervals for `tier1_allocate.c`. That
consumer took phi-free physical chains; #5002 retired it, after the 9700X
measured routing those functions through the CFG consumer neutral (speedtest1
and Lua's scripts within 0.1% in cycles and instructions, Tier 1's code a few
hundred bytes smaller, `sqlite3.c`'s `--tier1` compile unchanged). Its liveness
builder, its `test-tier1-liveness` command and the straight-line debug proof
went with it. Every function's liveness is now the CFG allocator's
(`tier1_cfg.c`, [the CFG guide](commands/tier1-cfg.md)), and the rest of legacy
Tier 1 goes under #5004.

What the file still holds is the CFG consumer's:

- `tier1_liveness_validate_plan`, the plan's own validation, which proves 16
  nodes at a time (`tier1_liveness_batch`, #1379): a node that is no call, asm
  result, unreachable or parameter, with at most one cover, an ordered and
  bounded use slice, a type its consumer takes and a pattern of a rule its
  operation may have, and whose effective uses are each of an uncovered, typed
  value before it in its block or in a later block. A use's node is found by a
  search of the batch's slice starts in a register, and a bit per value marks
  the usable ones. The other nodes take their own checks in order
  (`tier1_liveness_validate_node`), so the first error is the plan's; on
  sqlite3.c's `--tier1` compile 97.7% of nodes are proven in batches.
- `tier1_liveness_register_mask`, the general registers a caller may restrict
  Tier 1 to, and `tier1_liveness_parameter_mask`, a parameter's incoming
  register.
- `tier1_liveness_cfg`, the CFG the consumer emits over: the C driver's
  verified revision's, or a fresh one for standalone callers.

The file and its fixtures are original project C code.
