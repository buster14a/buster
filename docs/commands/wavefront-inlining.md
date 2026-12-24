# Wavefront: inlining in `buster-wf-opt`

Which calls of optimized code take the function's body, and how. Part of [the wavefront guide](wavefront.md), which has the tools, the
builds and the gates. [The optimizer's guide](wavefront-optimizer.md) has the rest of `buster-wf-opt`, and
[the generated-code guide](wavefront-codegen.md#calls-of-always_inline-functions-are-expanded-where-they-stand-5830) how `-O0` expands such
calls.

## Inlined calls in optimized code (#6090)

From `-O1` on, a call of an `always_inline` function takes the function's body. `c_wavefront_opt_inline.c`, which B1's sink includes,
has all of it. No other call is inlined yet. The next steps are in [#6090](https://github.com/buster14a/buster/issues/6090).

- **What is inlined:** every body, whatever its size and whatever is in it: loops, `switch`, `goto`, early returns. clang and GCC have no
  limit for these functions either. The tables hold bodies of up to 131,072 rows and 8,192 blocks, 64 of them in each other.
- **What stays a call:**
  - a function that is `noinline`, weak or variadic, returns twice or calls one that does, or calls itself. What returns twice says its
    declaration or its name, as clang has them, and the symbol keeps it (`BUSTER_WF_IR_SYM_RETURNS_TWICE`): in a caller of such a function
    B2 shares no spill slots either;
  - a body with a `static` object, `__func__`, a stack that grows or the address of a label;
  - a callee that B1 refuses or that `--bisect-fn` leaves out, and one with another `FENV_ACCESS` than its caller;
  - a call whose arguments don't fit the parameters.

  A function's `target` doesn't matter here, since it doesn't choose instructions. clang and GCC refuse a callee that needs more than its
  caller has, and we don't yet ([#6252](https://github.com/buster14a/buster/issues/6252)).

  A caller that needs such a body takes `-O0`'s code, which [expands the call](wavefront-codegen.md#calls-of-always_inline-functions-are-expanded-where-they-stand-5830)
  within its own limits.
- **Bodies with several blocks** are written for the compiler to tidy up, like RAD's sort, which gets the element's size and the comparison
  as arguments. So before the copy, `wf_inl_look_ahead` follows what the call says through the body: constants, functions' addresses and
  places in the frame.
  - **What it leaves out:** a block that nothing leads to, and rows with one value, which are constants where they are used. A branch or
    `switch` on a known value is a jump. A block with one way in goes on where the one before it ends, so a body with one way left is one
    block and needs no variables.
  - **Variables** are known at each block's entry, and where ways meet, eight at a time are compared. So a size that counts down stays
    known: `while (n >= 64)` with 24 never runs. A block whose entry changes is looked at again. This ends, since a value only goes from
    known to unknown. A body that needs more than about eight looks for each block is copied as if nothing were known.
  - **A call through a pointer** that is one function's address is a call of the function, if the number and the types fit, and takes its
    body where it is `always_inline`. The bodies being copied are a stack, and a function that is on it stays a call. One that is only
    passed by name is lowered before its user as well (`wf_inl_prepare`'s second scan).
  - **Objects in the frame** get a row each in the caller's entry, which reserves up to 256: the back end leaves out unused ones one by one.
  - **`?:` on a constant** has the value of one arm in B1, so what RAD chooses by a size is known (`wf_sink_end_dead_arm`).
- **Size:** RAD's `radlink` has 39% more code than with calls. Half of that is its 44 sorts, each of which is now one for its own type, as
  with clang. The other four programs have between 7% less and 4% more.
- **Vectors:** an operation on 16 bytes has one to four rows. C's vectors of 32 bytes live in memory
  still ([#6134](https://github.com/buster14a/buster/issues/6134)), so `_mm256_xor_si256` has 21. B1 reads and writes them 16 bytes at a time, and
  aligns their objects to more than that only where the program can see the address (`wf_b1_vec_ident_align`): it would take five
  instructions for each object.
- **Order** (`wf_inl_prepare`): a function is lowered before the first one that it goes into, its own callees first. A vector scan of the
  tokens finds each `name (`, and the name's binding says whether it is `always_inline`. A callee's check, `-O0`'s lowering, comes
  just before and once. Its finished rows stay for its callers and for its own code, which is written only if something refers to it.
- **Memory:** the rows of a function that goes into others stay for the unit. Any other function's make room for the next one's once its code
  is written (`wf_b1_drop_rows`), so the module needs little more than its longest function does, and its huge pages are counted by that
  (`tok_longest`). Compiles take 0.4% to 1.4% fewer cycles than with all rows kept.
- **The copy** (`wf_inl_take`): names, labels, types and modes are resolved in the rows. What changes is where a value is, so four rows at a
  time go over with their operands looked up in a table. A parameter's place is the argument. Calls, stack objects, branches, phis and
  pooled constants have a bit in a mask and go through the builder's own functions, which keep its counts. So do rows that a
  constant argument reaches, which fold again. A vector made of lanes is made anew, since B1 noted its lanes.
- **Variables:** a block writes its homes together at its end, so all values are read before the first write. What waits on the expression
  stack, the arguments, and what the bodies below have are read before a body begins another block.
- **Structures:** the body copies an argument at its start, so `f(a, &a)` sees the old `a`. The value of a body's only `return` is
  the call's. Where there are several, each copies its value into an object of the caller's. A function whose end is reached without one has
  no value, and no address to copy from.
- **Why a copy:** lowering the callee's tokens again at each call was built too. It takes 2% to 6% more cycles for RAD's programs, and
  12% to 20% more once small functions are inlined as well ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-inline-methods-6090-2026-12-23)).
- **Programs, in `wf_gates`' `self` gate:** `opt_exec/inline.c` has what the caller's code must keep: arguments, structures, names, control flow, stack objects,
  constants, calls, and the functions that stay calls. `opt_exec/inline_blocks.c` calls bodies of several blocks with arguments that say much,
  little and nothing of them. Both run at each level with `--opt-strict`, against clang's output. The object of
  `opt_exec/inline_sizes.c` shows what a program's output can't: functions with calls have the same size as with what is left of the bodies,
  no intrinsic and no function that is only passed on has code of its own, and calls that must stay calls are among the instructions that
  `objdump` reads. In a build with two planted ones that aren't, the check has to name exactly these.
- **A sort to time:** `opt_bench/inline_sort.c` sorts 8-byte integers or 24-byte structures with one body for both. It takes 1.2
  and 1.35 times the cycles of clang's code, where calls took 1.7 times as many.

  ```sh
  buster-wf-opt -O2 -c tests/wavefront/opt_bench/inline_sort.c -o sort.o && clang sort.o -o sort
  build/wf_bench --reps 21 --pair -- base ./sort-base u64 60 ::: head ./sort u64 60
  ```
- **Random programs:** `wf_opt_diff csmith` and `yarpgen` with `--inline --allow-refusals` make each generated function `always_inline`. Its calls have to
  take its body, or, with Csmith's odd seeds, may do either.
