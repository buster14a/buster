# Wavefront: inlining in `buster-opt`

Which calls of optimized code take the function's body, and how. Part of [the wavefront guide](wavefront.md), which has the tools, the
builds and the gates. [The optimizer's guide](wavefront-optimizer.md) has the rest of `buster-opt`, and
[the generated-code guide](wavefront-codegen.md#calls-of-always_inline-functions-are-expanded-where-they-stand-5830) how `-O0` expands such
calls.

## Self tail calls (#6538)

Before the inliner judges a finished body, `compiler/opt/b1_tail.c` turns direct calls of the function itself in return
position into jumps. This also runs with `-fno-inline`. A `return` of a conditional expression can be distributed over
the two arms when each jumps straight to a join that only returns their phi. The new entry reads the parameters once.
The next block has a phi per parameter with the initial value and one input per recursive edge. Swapping two arguments
therefore reads both old values. B1 rebuilds the edges in block order and recomputes the loops and leaf flag.

An integer sum, product, AND, OR or XOR can travel around the loop in one more phi. Each eliminated reduction must
use the same operation, with its other operand available before the call or a literal. Plain tail calls pass the
accumulator through. Every remaining return combines its result with the accumulator. Addition and multiplication wrap
at the result width because the new order can overflow earlier. In `fib(n-1) + fib(n-2)` the first call stays.

The call and definition must agree on parameter and result types. B1 keeps calls for replaceable definitions, variable
arguments, stack objects (even fixed ones), wide or aggregate values, label addresses, assembly, indirect calls and
functions that can return twice or call one that can.

## Sibling calls (#6538)

After inlining and register allocation, K-Emit can end a function with a jump to another function or through a pointer.
The IR must return exactly the call's result (or both return void), either immediately or through a return block
whose only work is selecting that result on this edge. K-Emit checks the IR even if a conversion or later computation
would leave the result in the same machine register. It drops the result copies and the return edge for that path.

This covers fixed-prototype scalar SysV calls. K-Emit keeps calls with narrow results, stack objects including
addressable parameters, dynamic allocation, realigned frames, wide or aggregate values, variable arguments, label
addresses or returns-twice functions. Wavefront rejects Win64 `ms_abi` in the front end, including pointer types.

For both direct and indirect scalar calls, B1 sets `BUSTER_WF_IR_CALL_MAYBE_VARIADIC` for a variadic signature
or a call without a prototype, including K&R. K-Match encodes those calls with `cc_scale` equal to one plus
the number of XMM argument registers. Even with no XMM arguments, that gives one. K-Emit requires zero.
The type at the call site matters. In C17, a call through `long (*)()` still promotes a float and a short to
double and int and stays a call even if the target has the compatible prototype `long (double, int)`.

The usual parallel copies set the argument registers. Stack arguments go to the named incoming slots at `rbp+16`
and above, after K-Emit has read the parameters. If even one slot would need padding or more space, the call stays.
An indirect target goes into `r11` before restoring the saved registers. After `leave`, `rsp` points at the original
return address with the same alignment as on entry. The jump pushes nothing, so each cycle needs only its largest
frame. The unwind row for the caller covers the entire jump, then the body row resumes if another block follows.
The encoder's final offset includes earlier branch growth and padding. Subtracting adjacent unrelaxed offsets
gives the exact length of these fixed exits (one byte for `ret`, three for `jmp *%r11`, five for `jmp rel32`),
excluding any alignment padding before the next block.

`-fno-optimize-sibling-calls` disables **both** the B1 self transformation and K-Emit's sibling jumps.
`-foptimize-sibling-calls` enables them again. The last flag wins, independently of `-fno-inline`.
`wf_gates --only self` inspects the transfers in `opt/exec/tail.c` and compares its deep runs with clang.

## Inlined calls in optimized code (#6090)

From `-O1` on, a call of an `always_inline` function takes the function's body, and so does a call of an ordinary function that is
[worth it](#ordinary-functions). `compiler/opt/b1_inline.c`, which B1's sink includes, has all of it.

- **`always_inline`:** every body, whatever its size and whatever is in it: loops, `switch`, `goto`, early returns. clang and GCC have no
  limit for these functions either. The tables hold bodies of up to 131,072 rows and 8,192 blocks, 64 of them in each other.
- **What stays a call:**
  - a function that is `noinline`, weak or variadic, returns twice or calls one that does, or calls itself. What returns twice says its
    declaration or its name, as clang has them, and the symbol keeps it (`BUSTER_WF_IR_SYM_RETURNS_TWICE`): in a caller of such a function
    B2 shares no spill slots either;
  - a body with a `static` object, `__func__`, a stack that grows or the address of a label;
  - a callee that B1 refuses or that `--bisect-fn` leaves out, and one with another `FENV_ACCESS` than its caller;
  - a call whose arguments don't fit the parameters.

  A direct evaluated call to an `always_inline` function whose `target(...)` requires an x86-64 feature absent from the
  caller (comparing each function's resolved 128-bit feature set against the translation unit's `-march=` / `-m<isa>`
  baseline using `compiler/target_x86.h`, generated by `src/buster/tools/dev/target_tables.c`) is refused by both
  drivers with clang's diagnostic ([#6252](https://github.com/buster14a/buster/issues/6252)). `buster-cc` applies
  `-march=x86-64|x86-64-v2|x86-64-v3|x86-64-v4|znver5|native` and `-mcx16`/`-mno-cx16`; `buster-opt` also applies the
  34 `-m<feat>`/`-mno-<feat>` switches in `wf_opt_isa_flags` (`sse3`..`avx512bf16`, `gfni`, `aes`, `vaes`, `adx`, `sha`).
  Under `-march=native`, `wf_target_host_mask_cold` probes host CPUID/XCR0 and leaves unmodeled feature bits enabled so
  no unprobed host feature can cause a false refusal. Unevaluated operands, constant-dead branches, non-`always_inline`
  callees and indirect calls stay valid; units with no `target(...)` attribute take a single zero check on
  `eng->fn_target_max`.

  A caller that needs such a body takes `-O0`'s code, which [expands the call](wavefront-codegen.md#calls-of-always_inline-functions-are-expanded-where-they-stand-5830)
  within its own limits.
- **Bodies with several blocks** are often written for the compiler to tidy up, like RAD's sort, which gets the element's size and the
  comparison as arguments. So before the copy, `wf_inl_look_ahead` follows what the arguments say through the body: constants, functions'
  addresses and places in the frame. If they say nothing, the body is copied as it is, by a plan that the function has for all such calls
  (`wf_inl_note_ways`).
  - **What it leaves out:** a block that nothing leads to, and rows with one value, which are constants where they are used. A branch or
    `switch` on a known value is a jump. A block with one way in goes on where the one before it ends, so a body with one way left is one
    block and needs no variables.
  - **Variables** are known at each block's entry, and where ways meet, eight at a time are compared. So a size that counts down stays
    known: `while (n >= 64)` with 24 never runs, and in an `always_inline` body a reducible loop that runs a known number of times
    unrolls strictly within 16 iterations, 128 kept rows and 512 raw rows (checked on every state visit, including the final iteration,
    with a 17th header visit allowed only for a top-tested exit; [#6293](https://github.com/buster14a/buster/issues/6293)), collapsing
    back to a single merged header if it hits an unknown exit branch or a limit. A block whose entry changes is looked at again. This
    ends, since a value only goes from known to unknown. A body that needs more than about eight looks for each block is copied as if
    nothing were known.
  - **A call through a pointer** that is one function's address is a call of the function, if the number and the types fit, and takes its
    body like one by its name. The bodies being copied are a stack, and a function that is on it stays a call. One that is only
    passed by name is lowered before its user as well (`wf_inl_prepare`'s second scan).
  - **Objects in the frame** get a row each in the caller's entry, which reserves up to 256: the back end leaves out unused ones one by one.
    When a body ends, the next one can use its objects.
  - **`?:` on a constant** has the value of one arm in B1, so what RAD chooses by a size is known (`wf_sink_end_dead_arm`).
- **Size:** RAD's `radlink` has 39% more code than with calls. Half of that is its 44 sorts, each of which is now one for its own type, as
  with clang. The other four programs have between 7% less and 4% more.
- **Vectors:** an operation on 16 bytes has one to four rows. C's vectors of 32 bytes live in memory
  still ([#6134](https://github.com/buster14a/buster/issues/6134)), so `_mm256_xor_si256` has 21. B1 reads and writes them 16 bytes at a time, and
  aligns their objects to more than that only where the program can see the address (`wf_b1_vec_ident_align`): it would take five
  instructions for each object.
- **Order** (`wf_inl_prepare`): a function is lowered before the first one that it goes into, its own callees first. One vector scan of the
  unit's tokens, before anything is lowered, notes each `name (`: whom each function calls, and how often each one is called. A function's
  check, `-O0`'s lowering, comes once, wherever it is needed first. Its finished rows stay for its callers and for its own code. A `static`
  function's code is written only if something refers to it.
- **Memory:** the rows of a function that goes into others stay for the unit. Any other function's make room for the next one's once its code
  is written (`wf_b1_drop_rows`), so the module needs little more than its longest function does, and its huge pages are counted by that
  (`tok_longest`). Compiles take 0.4% to 1.4% fewer cycles than with all rows kept.
- **The copy** (`wf_inl_take`): names, labels, types and modes are resolved in the rows. What changes is where a value is, so four rows at a
  time go over with their operands looked up in a table. A parameter's place is the argument. Calls, stack objects, branches, phis and
  pooled constants have a bit in a mask and go through the builder's own functions, which keep its counts. `wf_inl_note_rows` finds them
  once, 16 rows at a time. So do rows that a constant argument reaches, which fold again. A vector made of lanes is made anew, since B1
  noted its lanes.
- **Variables:** a block writes its homes together at its end, so all values are read before the first write. What waits on the expression
  stack and what the bodies below have is read before a body begins another block. A variable that is an argument isn't: it keeps its
  value until the body ends, so each block reads it where it is. That made SQLite's code 2.0% smaller, and Lua's parser 7.4%.
- **Structures:** the body copies an argument at its start, so `f(a, &a)` sees the old `a`. The value of a body's only `return` is
  the call's. Where there are several, each copies its value into an object of the caller's. A function whose end is reached without one has
  no value, and no address to copy from.
- **Why a copy:** lowering the callee's tokens again at each call was built too. It takes 2% to 6% more cycles for RAD's programs, and
  12% to 20% more once small functions are inlined as well ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-inline-methods-6090-2026-12-23)).

## Ordinary functions

A function's size is the number of its lowered rows, each of which is an operation. `wf_inl_worth` decides from it, once for a function, and
`wf_inl_here` for a call:

| Where a body goes | `-O2`, `-O3` | `-O1`, `-Os`, `-Oz`, `cold` functions |
| --- | --- | --- |
| Anywhere | up to 24 rows | 8 |
| In a loop | 56 | 8 |
| Where all calls of it together add at most 100 rows, or none at the lower levels | 96 | 96 |

- **What the calls add:** the body for each, less the call. If the function is `static` and no table refers to it, its own code goes away. So a
  `static` function's only call adds nothing.
- **A call that is left in a body** counts as 12 rows at `-O2`, except where the code gets no larger. A system call by `syscall` counts as one. Such a function spends its time in the
  other one, so taking its body saves a smaller share. This brings the same speed for a third less added code.
- **What it brings:** RAD's `radlink` takes 13% fewer cycles, `radbin` 18%, SQLite's speedtest1 10% and Lua's scripts 7%, for 5% to 14% more code.
  At `-O1` no program's code grows by more than 0.1%.
- **What it costs:** `sqlite3.c` takes 15% more cycles to compile at `-O2`, RAD's units and Lua's files 8% to 14%. At `-O1` it's 1% to 4%.
- **Limits:** a function takes ordinary bodies of up to 2,000 rows and one for each token of its own, and 4,096 bytes of the frame for their
  objects. A body with more than 1,024 bytes of objects stays a call. A function with over 352 tokens isn't looked at.
- **What stays a call as well:** a function that calls itself, a C17 `inline` definition without `static`, whose call may mean the external one,
  one that is weak by `#pragma weak`, and one with a `target`.
- **Options:** `-fno-inline` leaves only `always_inline`, and `__NO_INLINE__` defined. With `-fno-inline-functions`, a function has to be declared
  `inline`, as in GCC. `noipa` and `optnone` count as `noinline`.
- **What makes it cheap for the code:** a `static` function whose calls all took its body gets no code. An initializer that stores every byte of its
  object, as `String8 s = { text, length };` in many small functions, doesn't fill it with zeros first (`wf_sink_drop_fill`): 2% to 3% of RAD's
  code.
- **How the numbers were chosen:** by timing these programs on the 9700X, under #6090's budget for compiling `sqlite3.c`
  ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-small-functions-6090-2026-12-24)).
  Estimated call frequencies from the call graph were no better than chance, so the rule doesn't use any.

## Tests

- `wf_gates`' `self` gate runs `opt/exec/tail.c` at `-O2` with and without inlining, checks its output against clang
  and counts calls in the object. Both `count` and `total` run to depth 40,000,000. The tests also cover multiple
  recursive edges, a switch table, a loop without parameters, stack arguments, wrapping arithmetic, escaped
  addresses, `setjmp` and mutual recursion.

- **Programs, in `wf_gates`' `self` gate:** `opt/exec/inline.c` has what the caller's code must keep: arguments, structures, names, control flow, stack objects,
  constants, calls, and the functions that stay calls. `opt/exec/inline_blocks.c` calls bodies of several blocks with arguments that say much,
  little and nothing of them, `inline_objects.c` has what bodies do with objects, initializers and functions that something refers to, and
  `inline_unity.c` has a unity unit, whose static functions get code only once something refers to them. All run at each level and with
  `-fno-inline`, with `--opt-strict`, against clang's output.
- **Constants behind a cast:** `values/constant_arm.c` has `(a ? k : (int)1) || b || c` and its relatives in functions that are expanded. The block of an arm
  that is only a constant is used again for the next operand, so B1 takes the constant's row out of it, too (`wf_sink_decide`), and a body is only
  expanded if the operands of each two-way phi have earlier rows (`wf_inl_judge`).
- **The rule:** `opt/exec/inline_small.c` has a caller for each condition, on both sides of each limit. The caller's name says whether its call
  stays at `-O1`, at `-O2` and with the two options, and the gate reads it from the object. Two planted callers that say the wrong thing have to
  be found.
- **Sizes:** the object of `opt/exec/inline_sizes.c` shows what a program's output can't: functions with calls have the same size as with what is left of the bodies,
  no intrinsic and no function that is only passed on has code of its own, and calls that must stay calls are among the instructions that
  `objdump` reads. In a build with two planted ones that aren't, the check has to name exactly these.
- **A sort to time:** `opt_bench/inline_sort.c` sorts 8-byte integers or 24-byte structures with one body for both. It takes about 1.2
  times the cycles of clang's code for both, where calls took 1.7 times as many (`#6293` unrolled `copy`'s loops for 24-byte structures).

  ```sh
  buster-opt -O2 -c src/samples/compiler/opt/bench/inline_sort.c -o sort.o && clang sort.o -o sort
  build/wf_bench --reps 21 --pair -- base ./sort-base u64 60 ::: head ./sort u64 60
  ```
- **Random programs:** `wf_opt_diff csmith` and `yarpgen` with `--inline --allow-refusals` make each generated function `always_inline`. Its calls have to
  take its body, or, with Csmith's odd seeds, may do either.

## Aggregate and scalar promotion (#6315, #5759)

- **B1 split & IR ops:** non-escaping `<= 16 B` register-ABI struct parameters, locals, and ternaries split directly in B1 into scalar SSA fields (`wf_b1_decl_split_agg_cold`, gated to `<= 192`-token functions and `<= 6` split fields), lowering register-ABI calls and returns through `agg.get`, `agg.make`, and `agg.make2` with zero frame memory.
- **Block-scoped `&x` & scalar/union promotion (`compiler/opt/promote.c`):** address-taken checks narrow to inner block scopes (`#5759`) for split-struct locals, and a post-B1 AVX-512 scalar promoter folds non-escaping `<= 16 B` allocas, `late_alloca` sub-objects, same-size pointer-cast punning (`*(T*)&x`, re-armed in `<= 512`-token functions), and small unions (in `<= 512`-inst functions) for non-giant functions (`<= 8,192` instructions).
- **Fixture:** `src/samples/compiler/opt/exec/promote.c` (checked in `wf_gates`' `self` gate, including zero-frame-memory checks on `str8_size_only`, `str8_skip`, and
  `pun_fp_bits`).
