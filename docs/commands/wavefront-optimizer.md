# Wavefront: `buster-wf-opt`

The optimizing driver: its code, its encoder, the checks on B1 and B2, and the differential runs of whole programs. Part of
[the wavefront guide](wavefront.md), which has the tools, the builds and the gates.

## Suites, checkers and recognizers

- **Optimizing-path M0 runtime/legality suite (`wf_opt_bench`, `tests/wavefront/opt_bench/`):**
  ```sh
  clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_opt_bench.c -o build/wf_opt_bench -lm
  ./build/wf_opt_bench --self-test
  ./build/wf_opt_bench --check-m0 --repo . --clang clang --wf-cc build/buster-wf-cc --host-arch znver5 \
      --sqlite /var/lib/buster-9700x/corpora/preprocessor-391e729af658/sqlite \
      --speedtest /path/to/speedtest1.c --lua /path/to/lua-5.4.8/src
  ```
  Covers the restored 28-kernel array/numeric loop suite (`tests/wavefront/opt_bench/array_loops.c`, `tests/wavefront/opt_bench/array_loops_harness.c`), Track-2 plain + legality + guard-page + C17 `[static N]` + AVX-512 hand ceilings (`tests/wavefront/opt_bench/track2_plain.c`, `tests/wavefront/opt_bench/track2_legality.c`, `tests/wavefront/opt_bench/track2_c17_static.c`, `tests/wavefront/opt_bench/track2_hand.c`, `tests/wavefront/opt_bench/track2_harness.c`), Lua 5.4.8 (33 units x 3 link orders x 5 scripts), and `speedtest1` (`--verify`).

- **T3.1 early-exit scan census (`--t3-report`, `--t3-expect`, `wf_t3_trips`, #4969):**
  `src/buster/compiler/c_wavefront_opt_t3.c` is a report-only recognizer over B1's `WfOptIr`: an innermost natural
  loop with one entry and one back edge whose header carries affine IVs only (one is the scan's: an index stepping
  one element or a pointer stepping the element size; the others are recomputable from the exit index), that loads
  one element stream (or a table indexed by the element), has no store, call, `volatile`, atomic or trapping
  division, branches only on the element against invariants and the IV against a bound, has an exit that depends
  on the element and leaves nothing but IVs live after it. `--t3-report PATH` appends one TSV row per natural loop
  (unit, function, loop ordinal, header block, blocks, verdict or `outer`, predicate form `eq`/`eq_set`/`range`/
  `table`, element bytes, `idx`/`ptr`, `bounded`/`sentinel`, equality, range and table leaves, secondary IVs) and
  prints the totals; `--t3-expect` checks `tests/wavefront/opt_t3/scans.c`'s `// t3:` lines (the self gate runs it).
  ```sh
  ./build/wf_opt_b1_test --file "$corpus/sqlite/sqlite3.c" --t3-report sqlite.tsv -w -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION
  ./build/wf_opt_b1_test --file tests/wavefront/opt_t3/scans.c --t3-expect
  ```
  Trip counts: preprocess a unit, take the census of the `.i` itself (the rows name it), rewrite it, build and run:
  ```sh
  clang -std=c17 -O2 -Wall -Wextra -Werror tools/wavefront/wf_t3_trips.c -o build/wf_t3_trips
  clang -std=c17 -O2 -Wall -Wextra -Werror -c tools/wavefront/wf_t3_trips_rt.c -o build/wf_t3_trips_rt.o
  clang -E -w $FLAGS unit.c -o unit.i
  ./build/wf_opt_b1_test --file unit.i --t3-report census.tsv --no-verify -w
  next=$(./build/wf_t3_trips instrument unit.i census.tsv "$first_id" unit.t3.c map.tsv)
  clang -O2 -w -c unit.t3.c -o unit.o   # link every unit with build/wf_t3_trips_rt.o
  WF_T3_OUT=counts.tsv ./program ...
  ./build/wf_t3_trips report map.tsv counts.tsv
  ```
  The rewrite maps a function's k-th natural loop to its k-th loop keyword (B1 makes a loop's header at its
  keyword) and skips a function whose keyword count differs (loops made by `goto`). The census and histograms for
  `sqlite3.c`, Lua, musl, RAD, the compiler's `main.c`, speedtest1 and Lua's scripts are in [the T3.1
  record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-t3-census-4969-2026-12-21).

- <a id="homes-5601"></a>**Homes: the variables that several blocks use (`src/buster/compiler/c_wavefront_opt_ir.{h,c}`, #5601).** B1
  makes no phis for them. Such a variable has one *home* for its whole life, and each block writes its homes at its end:
  ```text
  fn @sum(i32) -> i32 [leaf, loop_count=1] {
  homes [i32, i32]
  bb0:
    %0:i32 = param 0
    %1:i32 = iconst 0x0000000000000000
    home_write %h0 = %0
    home_write %h1 = %1
    br bb1#0
  bb1:
    %4:i32 = iconst 0x0000000000000000
    %5:i1 = icmp sgt %h0, %4
    cond_br %5, bb2#0, bb3#0
  ```
  - **Numbers.** `%hN` is the value `inst_count + N`. `home_tys` has its type, and each block a range of `home_writes`, pairs
    of a home and the value it gets.
  - **Meaning.** All writes of a block happen together, at its exit: `home_write %h0 = %h1` with `home_write %h1 = %h0`
    exchanges the two. The block's rows, its terminator too, read what the homes held before. A phi of the next block
    reads what they hold after. A home that nothing has written yet is undefined.
  - **Which variables have none** (`wf_opt_ssa_var_is_value`). One that is written once, in the entry block or by its own
    declaration, is that value in every block. It isn't if a `case` or `goto` label stands in its scope behind the
    declaration, since control can then get there without it.
  - **In B2** a home has one register or spill slot. K-Match lets the operation that computes a value write it into the home at
    once, if nothing reads the old value after that and no call follows. The other writes become a batch of `HOME_MOV`s in
    front of the terminator, which K-RA turns into moves as it does an edge's. A terminator that reads a home of which its
    block changes the value gets a copy of the old one.
  - **A call counts only where a value is alive** (`wf_b2_soa_ra_exact_hazards`). K-RA gives a value one interval from its
    first to its last place, and a variable's has stretches in between in which nobody needs it.
  - **Back to SSA.** `wf_opt_homes_to_ssa` makes phis of homes again, which the loop passes T1 and T3 read.
  - **Binary dumps** (`wf_opt_b1_test --dump-bin`) have the format's version in them. `wf_opt_load_bin` reads version 3, the
    first with [each function's features](#values-of-32-and-64-bytes-in-registers-6125), and refuses any other by its number. A
    stored structure that changes needs the next version. A static assertion has the structures' sizes, and `wf_opt_test --ir`
    a stored dump, which must stay the same function.

- <a id="b2s-checker-5834"></a>**B2's checker (`wf_opt_b2_test --verify`, `src/buster/compiler/c_wavefront_opt_b2_verify.c`, #5834):**
  ```sh
  clang -std=c17 -O3 -march=native -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function -Isrc \
      -Itools/wavefront tools/wavefront/wf_opt_b2_test.c -o build/wf_opt_b2_test -lm
  ./build/wf_opt_b2_test --dump sqlite3.wfir --verify          # check K-LiveDCE, K-Match and K-RA on every function
  ./build/wf_opt_b2_test --dump sqlite3.wfir --faults          # seed faults in their output; --every-fault: each class
  ```
  K-LiveDCE's block order, live set and live-in sets are checked against the CFG. Each group of K-Match's operations is
  checked against the IR row it names: opcode, condition, width, address, symbol, immediate, branch and jump targets, ABI
  argument registers and operands. Each of K-RA's is checked against the selected operation its certificate
  (`WfOptPhysCert`) names, by simulating which value every register and spill slot holds, across every edge; offsets,
  fixed registers and `callee_saved_mask` are checked too, and a selected operation without an allocated one fails. The
  certificate only names things: the checker takes no value or opcode from it. The checker shares the layout header
  (`c_wavefront_opt_b2_layout.h`) and the IR's reader with the producer and nothing else, and `wf_gates`' `build` gate
  compiles it alone and checks its includes. What an opcode does is not checked there but [by running
  it](#running-b2s-operations-5833), and the file's header lists the moves that K-RA leaves to the code generator. It
  works out for itself where System V puts every argument, parameter and result, which way a floating comparison must go
  to be right for a NaN, and which registers an operation clobbers. `--faults` (`tools/wavefront/wf_opt_b2_faults.c`)
  changes one thing at a time in B2's finished output, 45 classes sampled across the module, and fails if the checker
  accepts one, unless the change did nothing: the location already held the right value, or a borrowed register's value
  was not read again, by the test's own walk over the unchanged stream. `wf_gates` runs it on `sqlite3.wfir`, `lvm.wfir`
  and `tests/wavefront/opt_b2/faults.c`, the last also under ASan+UBSan. Eight more classes need values of 32 or 64
  bytes, which no C program has yet: `--exec` seeds them in its generated functions.

- <a id="b2s-contract-5829"></a>**What B2 tells the code generator (#5829).** `c_wavefront_opt_b2_layout.h` has every
  operation's operands; the parts that a stream of registers and opcodes can't show are:
  - **Calls and returns.** B1 classifies aggregates as `-O0` does (`wf_sysv_struct_class`) and says so in the IR: a
    parameter, a return and a `va_arg` have a class (`enum WfOptAbiClass`), and a call has a size and a class for the
    aggregate it returns and each it passes, a sign for each `char` and `short`, and a bit when the callee may be
    variadic, which sets `%al`. The text form has them as `abi`, `signed` and `variadic`, and the IR verifier checks them:
    a call's sizes are those of the values it passes, and when the module defines the callee, that takes and returns the
    same sizes by the same classes, at each of its return sites. K-Match makes stack arguments first, then the register
    arguments, which are one parallel copy that only the call follows, then the call.
  - **IR without classes,** such as a dump older than them, is valid and can be interpreted, since the IR interpreter
    passes aggregates by value. It can't become code: B2's checker refuses every aggregate parameter, return value,
    argument, call result and `va_arg` without a class (`--self-test` has one of each).
  - **Aggregates** are addresses of copies in the frame. `COPY` and `FILL` are at most 64 bytes, through a scratch
    register; larger ones are `MEMCPY` and `MEMSET`, which clobber what a call does.
  - **`__int128` and `long double`** arithmetic is one `WIDE` operation that names the IR's opcode and types.
  - **Floating comparisons (#5832).** `<` and `<=` compare the operands the other way round, so that a NaN makes them
    false. `==` and `!=` have conditions of their own, `BUSTER_WF_B2_CC_OEQ` and `_UNE`, which are two x86 conditions
    each.
  - **Borrowed registers (#5946).** An operation that needs more registers than are free saves one below the spill slots
    and gives it back after; a switch or a computed `goto`, after which nothing can, reads its operand from the slot
    instead. A constant has none and is put into the second scratch slot for that.
  - **Narrow integers (#5947).** The bits of a register above an 8- or 16-bit value are undefined, and an `i1` is a byte
    that is 0 or 1. So the IR verifier refuses division, variable right shifts and conversions to floating point of fewer
    than 32 bits, a sign extension of an `i1`, arithmetic on one, and an address index of 32 bits. C's promotions never
    make them, and a pass must not either.

- <a id="running-b2s-operations-5833"></a>**Running B2's operations (`src/buster/compiler/c_wavefront_opt_b2_interp.c`,
  `tools/wavefront/wf_opt_b2_exec.c`, #5833):**
  ```sh
  ./build/wf_opt_b2_test --exec                       # generated functions, as operations and as native code (15 s)
  ./build/wf_opt_b2_test --exec --dump sqlite3.wfir   # the functions, and whether they run every shape of operation in it
  ./build/wf_opt_b2_test --exec --only-fn fcmp_olt_f64_jcc   # one function: its IR, operations, native code
  ./build/wf_opt_b1_test --op-families --run-b2
  ./build/wf_opt_b1_test --ctest "$C/c-testsuite/tests/single-exec" --run-b2
  ```
  An interpreter for `WfOptPhysMop` runs what K-Match and K-RA made of a function, and `wf_opt_interp` runs its IR. The
  returned value, the output, the ordered volatile, atomic and external events and all memory must be the same. The machine
  has the general and the 32 vector registers, the flags and each frame's spill slots, and shares the IR interpreter's memory,
  libc and definedness model. Its semantics come from the instruction set and the ABI, never from K-Match's tables, which the
  `build` gate checks as it does for the checker. An operation without a meaning is refused by name.
  - **What the IR still tells it,** because the operation doesn't say: the types and classes of a call's arguments and of
    the parameters, a conversion's source type, a switch's cases and which accesses are volatile. A fault in those is the
    checker's to find.
  - **`--exec`** generates about 6,800 functions as IR text (`tools/wavefront/wf_opt_b2_exec_cases.c`): each selection
    pattern by type and address form, each instruction of `x86.un` and `x86.bin`, each operation of `vec.un` and
    `vec.bin` with operands that end there and that live on, all 14 floating predicates with NaN and both zeros, 21
    sizes and classes of aggregates and 16-byte vectors passed, returned and read by `va_arg` with registers left and
    without, `__int128` and `long double`, switches with ranges and with enough cases for a jump table, calls through a
    spilled pointer, 200 random functions with more live values than registers, 60 with more live vectors, and 102 loops
    whose back edge borrows a register among doubles and a 16-byte value (#6100). Each runs over up to 1,000 combinations
    of boundary values. Every one must match, and B2's checker must accept it. Ten kinds of fault are then seeded one at
    a time, and some input must show each. With the ones below there are about 24,000 functions, and 1,105 with
    [values of 32 and 64 bytes](#values-of-32-and-64-bytes-in-registers-6125) are among them.
  - **Loops (`tools/wavefront/wf_opt_b2_exec_loops.c`, #5601):** about 1,350 of these functions are loops. Most have one block
    that updates a variable with every operation, type and order of operands, reads its old or its new value again, or
    ends in a branch on what the block changes: a condition, a pointer or index that a load goes through, a switch's index.
    Each runs alone and among 20 other variables, half of which start from one constant in pairs.
  - **Twins with homes (`tools/wavefront/wf_opt_b2_exec_homes.c`, #5601):** each function with phis has a twin, `X_homes`, in
    which [homes](#homes-5601) take their place and one more is written and never read. Every second one keeps about a
    quarter of its phis. `wf_opt_homes_to_ssa` makes another, `X_rebuilt`, of that one. Both must do what the function does,
    about 4,200 of them.
  - **Twins beside wide values (`tools/wavefront/wf_opt_b2_exec_wide.c`, #6125):** every other function X, about 11,000 with
    those twins, has one more, `X_beside`, with 1 to 36 values of 32 or 64 bytes alive from the first row to each `ret`. Up to
    four change places in its loops. Whatever B2 does for X's own values must leave all their bytes alone.
  - **Thread-local objects (the same file):** 832 functions load, store, update, compare, convert and point to one of the module's
    own and one from outside, at a fixed address and with an index, some with no general register to spare.
  - **Controls:** a wrong register, an unknown operation and a missing output are planted in every random function, and none
    may match. Nor may two `long double`s that differ in the exponent alone, though both are 0 as a `double`.
  - **Native code (`tools/wavefront/wf_opt_b2_native.c`, #6125):** `--exec` then puts each function through K-Emit and the
    encoder as well, for a processor with BMI and BMI2 and for baseline x86-64, and calls it with the same inputs. It must
    give the IR's result and output, and every bit of the globals that the IR's run defines. It must write nothing beside
    them, and leave each register and mode that a call keeps as it was. A result narrower than 32 bits must come extended,
    as the IR's `ret` says. The stack pointer takes every multiple of 16 in turn, unless an argument in memory asks for more.
    - **Other registers:** about 5,300 functions with nothing but wide values in vector registers run once more with `xmm1` to
      `xmm15` exchanged for `xmm17` to `xmm31`. K-Emit then moves parameters and arguments that K-RA left in place.
    - Code, constants, stack and globals lie in one block of memory, and the interpreters use its addresses, so that a
      pointer is the same number in all three runs.
    - The code runs in a process of its own. If it ends that, the test names the function and its arguments and goes on
      with the next one.
    - `b2n_refusals` counts the functions that K-Emit refuses, by reason. A change of a count fails the test. A twin beside
      wide values must be refused exactly when its original is.
    - **Upper halves:** all 32 vector registers are filled whole before a call, and by every function outside after it. At
      each call of one and at the return, `xmm0` to `xmm15` must have theirs clear if the running function writes to one, and
      as they were if neither it nor a function that it calls does.
    - Six functions with `__m256i` or `__m512i` arguments are IR for the interpreters and compiled by clang here.
    - Eight kinds of mistake are planted in the code of eight functions each, and must be found: a wrong operation, a
      register that doesn't come back, a store right behind a global, one to the unreadable page behind it, a missing and a
      needless `vzeroupper`, a wide value stored to the next slot, and 16 bytes of one stored. So must code that returns a
      `long double` whose exponent alone is wrong. That wide slots are aligned is read from the code.
    - A mistake that a caller and its callee share, such as which registers an aggregate is returned in, doesn't show
      here. `tests/wavefront/opt_exec/abi.c` finds those, with another compiler on the other side.
  - **Programs:** all 27 op-families match, and 219 of c-testsuite's 220; `00144.c` is stopped by the IR interpreter. An
    operation that names a thread-local object reads this thread's, and the interpreter has one thread.
  - `wf_gates`' `opt` gate runs all of these, the `--dump` form on `sqlite3.c`, and `san` runs `--exec --inputs 40` under
    ASan+UBSan. With fewer inputs than usual only every fourth function has a twin beside wide values, and nothing is planted.
    A new K-Match pattern that SQLite uses fails the `opt` gate until a generated function runs it.

- **Loop transform T1 recognizer, report-only (`wf_opt_b1_test --t1-*`, `src/buster/compiler/c_wavefront_opt_t1.c`,
  #4967 T1.1):**
  ```sh
  clang -std=c17 -O3 "${zen5[@]}" -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function -Isrc -Itools/wavefront \
      tools/wavefront/wf_opt_b1_test.c -o build/wf_opt_b1_test -lm
  ./build/wf_opt_b1_test --t1-self-test
  ./build/wf_opt_b1_test --file tests/wavefront/opt_bench/track2_plain.c --t1-list
  ./build/wf_opt_b1_test --batch units.list --t1-report [flags...]
  ```
  Finds strict floating sums in innermost loops of B1's IR, a register sum (a floating header phi whose latch value is
  a chain of `fadd`/`fsub`/`fma` links back to it) or a memory sum (a store of such a chain from a load of the same
  loop-invariant address), and gives each the first of #4967's conditions the IR shows it fails: `fast` (reassociation
  allowed), `single` (no enclosing loop), `effect` (a call, inline asm, volatile or atomic access, or another store in
  the inner loop), `bound` (the inner trip count may move with the outer index), `stride` (an operand or the result is
  not affine with unit stride across the outer index, as in matrix times vector) or `unit` (a T1 candidate; overlap
  stays a run-time check). `--t1-list` prints one `t1-sum` line a sum (unit, function, shape, `reg`/`mem`, type).
  It changes no IR and is not linked into `buster-wf-opt`. `wf_gates`' `opt` gate runs `--t1-self-test`'s 15 shape
  fixtures with `--op-families`. The census over the corpora, its clang 23 remark cross-check and the scripts that
  rerun both are in
  [buster-performance's record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/t1-recognizer-census-2026-12-21).

## The encoder corpus (#5525)

Bake-off B4 (`Opt-10.2`) chooses the optimizing path's machine encoder. Its arms read frozen input and are judged on the
objects they write; `Opt-10.1` is that input and that judge.

| Part | File | What it holds | Made by | Proved by |
| --- | --- | --- | --- | --- |
| 1 | `sqlite3.wfo0` | `sqlite3.c`'s -O0 machine ops (`WfMop`, 8 bytes) | `buster-wf --dump-mops` | `buster-wf --replay-mops` |
| 2 | `sqlite3.wfenc`, `lvm.wfenc`, `raddbg.wfenc` | B2's code for `sqlite3.c`, Lua's `lvm.c` and `raddbg_main.c`, one 16-byte record an instruction | `wf_opt_b2_test --dump-enc` | `wf_opt_corpus_test --verify-enc` |
| 3 | `synthetic.wfevex` | #5650's vector, opmask and displacement-boundary instructions | `wf_opt_enc_wide_test --dump-fixture` | its LLVM MC parity, and `--compare` |

`tools/wavefront/wf_opt_corpus.h` defines the first two formats and reads them. A file is complete when an encoder needs
nothing else of the compiler, which is what the last column shows:

- **`--replay-mops`** encodes the recorded mops again with the -O0 encoder and compares `.text` and the relocations with the
  recorded ones, byte for byte. A label is a number within its tile, so the file lists the tiles; it also lists the functions,
  whose addresses the encoder sets, and the raw relocations. A frame size that the lowerer wrote into `.text` after the
  prologue was encoded is put back into its mop. A unit with over-aligned locals, whose prologues are rewritten in `.text`, is
  refused. A file replays with the encoder tables it was recorded for, whose CRC it holds.
- **`--dump-enc`** finishes B2's output (`wf_opt_finalize.c`), as `WFMOP1`, the allocator's own dump, cannot be encoded: it has
  no layout, edges, prologues or parameter types. The stream has blocks in
  their final order, edge moves placed, and one record for each instruction. What B2 leaves undecided (large aggregate copies,
  varargs, `__int128` arithmetic) is a call to a helper: 0.3% of SQLite's instructions and two of `lvm.c`'s. The code has B2's
  instructions, registers and branch distances, but is never run: argument moves are in B2's order, which is no parallel copy.
- **`--verify-enc`** prints a stream as assembly, which clang assembles (`-o` keeps the object, B4's reference), and checks that
  the decoded object has the stream's instructions and that every branch, call, symbol and jump table entry refers to what the
  stream says.

`wf_opt_corpus_test --compare REF CAND` is the judge. It accepts any encoding of the same instruction (`imm8` for
`imm32`, `rel8` for `rel32`, `disp8`, a shift by one, a 32-bit move of a constant to a 64-bit register, `xchg`'s
registers in either order, VEX for EVEX where the name says only how large a masked lane is and nothing is masked, as in
`vpand` for `vpandd`) and padding, and nothing that changes a value or a flag: `xor %eax, %eax` is not `mov $0,
%eax`, and `xchg %eax, %eax` is not a no-op. References compare by where they lead, a function and the ordinal of an
instruction in it or a symbol and an offset, whether they are relocated or resolved, and count the bytes between a
relocated field and the end of its instruction. The other loaded sections compare byte for byte, with their relocations
and the symbols other objects see; `.eh_frame` is left out. `--self-test` has a pair of bodies for each of these rules,
and `--decode` says whether the judge can read an object at all, without a reference.

The gates check these properties of whatever the compiler writes that day (`self`: the self-test, part 3 and a replay across
three raw-relocation drains; `sqlite`, `lua`, `rad`: parts 1 and 2). They pin no hash, since any change of code generation or of
the host's C headers changes the files. What is frozen is one set of files, in buster-performance's record
[wavefront-opt10-encoder-corpus-5525](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt10-encoder-corpus-5525-2026-12-22),
whose README has their hashes, sources and commands. Make them again only to replace that set. The corpus's own headers make
SQLite's and Lua's the same on every host (B1 predefines `__OPTIMIZE__`, for which glibc's `<stdio.h>` wants a header the
corpus lacks, unless `__NO_INLINE__` is defined):

```sh
flags=(-w -nostdinc -isystem "$C/headers/usr/lib/clang/23/include" -isystem "$C/headers/usr/include" -D__NO_INLINE__
    -I"$C/sqlite" -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION=1)
buster-wf --dump-mops sqlite3.wfo0 "${flags[@]}" -c "$C/sqlite/sqlite3.c" -o sqlite3-O0.o
buster-wf --replay-mops sqlite3.wfo0
wf_opt_b1_test --file "$C/sqlite/sqlite3.c" --dump-bin sqlite3.wfir "${flags[@]}"
wf_opt_b2_test --dump sqlite3.wfir --verify --dump-enc sqlite3.wfenc
wf_opt_corpus_test --verify-enc sqlite3.wfenc -o sqlite3-ref.o
wf_opt_corpus_test --compare sqlite3-ref.o candidate.o
```

## The encoder (`wf_opt_enc_test`, #5829)

`src/buster/compiler/c_wavefront_opt_enc.c` turns the optimizing path's machine ops (`WfOptPhysMop`) into x86-64 code:
64 ops at a time through byte tables, every branch short at first, then the branches that don't reach widened until
none is left, then one compress per four ops. `c_wavefront_opt_enc.h` has the operand rules of every op, the job
interface and the memory contract. Give a job several small functions, so that batches are full. An op the encoder
can't express exactly (a pseudo-op, a register of the wrong class, a missing operand, an untied two-address op, a width
without a form) is refused with its index; nothing falls back or is guessed. K-Emit makes its jobs
([below](#optimized-code-buster-wf-opt--o1-and-up-5829)).

**Vector and mask instructions** ([#6125](https://github.com/buster14a/buster/issues/6125)) are the ops from 192 on.
`c_wavefront_opt_vec.h` has their record and the one list of them, 248 so far. K-Emit makes the moves of 32 and 64 bytes,
their exchange and `vzeroupper`, and nothing makes the others yet. A job without one runs the loop above alone. In a job with
one, that loop runs with these ops blank, then a second one writes them and sets every offset again. An instruction takes the
shorter of its VEX and EVEX forms, counting the displacement, and VEX when both are as long. It is refused when the job's
`isa` has the features of neither, or its operands fit neither.

```sh
clang -std=c17 -O3 "${zen5[@]}" -fno-stack-protector -fno-strict-aliasing -Wall -Wextra -Werror -Wno-unused-function -Isrc \
    tools/wavefront/wf_opt_enc_test.c -o build/wf_opt_enc_test
./build/wf_opt_enc_test --self-test
./build/wf_opt_enc_test --dump sqlite3.wfir --check     # B2's stream for a dump of wf_opt_b1_test --dump-bin
./build/wf_opt_enc_test --dump sqlite3.wfir --iters 1000
```

The test prints each op as AT&T assembly from the operand rules, without the encoder's tables, has clang assemble it,
and has the encoder corpus's judge (`wf_opt_objsem.c`, [above](#the-encoder-corpus-5525)) compare the two objects, so
they may differ in length. No instruction may be longer than LLVM's, except `xchg` with `rax` and a shift by one, whose
one-byte-shorter forms the encoder leaves out, and a branch that these put out of `rel8`'s reach. `--self-test` covers
every op over its operands' edges, chains of branches around `rel8`'s limits, the refusals, page ends, and a changed byte
the comparison must notice. `--dump` leaves out the ops of B2's stream that aren't one instruction and says how many.

The names, lengths and operands of the vector instructions are listed again in `wf_opt_enc_vec_cases.c`, from the manual.
From that list the test makes ops that LLVM must agree with, no longer than either of LLVM's forms, and ops that are wrong
in each way an instruction can be, which must be refused. Which features a form needs is GNU `as`'s to say (`--as PATH`),
since LLVM's assembler takes them all: under each of 25 sets of features the encoder takes what `as` takes. The exception
is 31 instructions whose 16- and 32-byte EVEX forms `as` 2.42 to 2.47 takes without AVX512VL, against the manual. Which
instructions read the register that they write is the processor's to say, since LLVM's text and bytes are the same for both
kinds: the test runs each one twice, with other bits in that register alone.
`--vectors --iters N` times a stream of vector instructions alone.

On the 9700X the 189,082 encodable ops of `sqlite3.wfir` take 1.61 M `cycles:u` with relaxation, 8.5 an op, warm; #5520's
budget for the whole stream is 2.80 M.

## Optimized code (`buster-wf-opt -O1` and up, #5829)

`c_wavefront_opt_codegen.c` takes one captured function through B1, B2, K-Emit and the encoder, and appends it to the
engine's object, where the unit's other functions and data are too. A function that the path can't compile takes `-O0`'s
code. The driver says so only when asked:

- **`--opt-strict`** fails the unit at the first function that the path can't compile, with its name and the reason, and
  leaves no object.
- **`--opt-report`** prints the same for each such function, and the unit compiles.
- **`--opt-verify`** (#5524) runs the IR verifier on what B1 builds, and [B2's checker](#b2s-checker-5834) on its live
  rows, its selection and its allocation. A rejection is a fault of this compiler, so it fails the unit, and nothing takes
  `-O0`'s code instead. The code doesn't change, and `sqlite3.c` takes about twice as long. Without the option nothing runs.
  **`--opt-verify=FILE`** also writes [a record](wavefront-checks.md#the-object-checker-wf_objcheck-5837) of each object to `FILE` (#6014).
- **`--opt-list`** prints `wf_opt_fn: INDEX NAME STATE` for each function: the index that `--bisect-fn` takes, and `optimized`,
  `optimized verified`, `O0` or `unused`.
- **`--bisect-fn=FIRST..LAST`** optimizes only the functions with these indexes. [`wf_opt_diff`](#differential-runs-wf_opt_diff-5524)
  searches with it.

Vector code for loops written in SPMD C, and for ISPC programs, has [a contract](../spmd.md) and isn't built yet. It needs wide
vectors and masks in registers, which have [a design](../wavefront-vectors.md). The first part of that is there:
[values of 32 and 64 bytes](#values-of-32-and-64-bytes-in-registers-6125).

A refused function leaves nothing in the object. Only the last step writes there, and a function that fails in it, at a
full section say, has its constants, data, relocations and symbols taken back (`wf_opt_codegen_append`).

**What falls back:** complex and binary128 values, aggregates passed at an alignment above 64 bytes or returned at one above
16 (vectors are not), with an AVX target a packed structure of a 32- or 64-byte vector as a named argument (its place on the
stack has another alignment than the register's class), inline assembly but for the forms below, atomic updates that need a
compare-exchange loop, variably modified types but for the arrays that `wf_b1_lowers_vla` names, tables of label differences
and thread-local ones of labels, `__builtin_signbit`, and calls of an `always_inline` function that nothing defines but inline
and that [can't be inlined](#inlined-calls-in-optimized-code-6090). The report names the assembly's template and
the called function. c-testsuite, `sqlite3.c`, `shell.c`, Lua and RAD have none of these (#5994).
`-g`, `-fPIC` and `-ffast-math` still refuse the unit. B1 reserves room for a function's IR by its tokens, and builds one that
needs more again with eight times as much.

**Checks come first.** `-O0`'s lowering has the constraint checks (#5564), and they are off while it builds the IR. So each
function is lowered by `-O0` first. An error is the unit's, with `buster-wf-cc`'s message. Otherwise the object goes back to
where it was (`wf_opt_codegen_rewind`), and the function is optimized. A static or inline function that only `-O0`'s code
called is checked at the end.

**B1 folds constants** as it emits (`wf_b1_fold`): integer operations and conversions of up to 64 bits on constants, and
operations that a constant leaves without effect. A multiplication by a power of two is a shift, which an address can hold. A
division by zero, one that overflows, and a shift past the width stay as they are, since they may never run.

**K-Emit** (`c_wavefront_opt_emit.c`) turns B2's allocated operations into the encoder's, one instruction each:

- **Frame:** `-O0`'s prologue with `%rbp`, which `.eh_frame` describes, then pushes for `callee_saved_mask`, B2's locals and
  spill slots, and the outgoing arguments at `%rsp`. Wide spill slots lie right above those.
- **Layout:** blocks in B2's order, without jumps to the next one. An edge's moves go into its only predecessor or successor,
  on the branch's fall-through path, or into a stub after the function.
- **Calls and parameters** are parallel copies by the System V classes that the IR has for each aggregate. The classes of
  memory say what the argument's place is a multiple of, 8, 16, 32 or 64. A function that passes one aligned to more than 16
  rounds `%rsp` down once, in its prologue and after each `alloca`, since the frame is addressed from `%rbp`. One aligned to
  more than 64 falls back.
- **`switch` (#5828):** `-O0`'s rule. From 48 cases, over a span of at most 10 times the values they cover and 4,096 entries,
  a table of 32-bit offsets follows the `jmp`; smaller and sparser ones are compared case by case.
- **Thread-local objects (#5994):** B2 names one as `[symbol + offset]`, like any other, and a pass over the finished stream
  makes the operand this thread's (`wf_ke_thread_locals`). One that the unit defines is `%fs:symbol@tpoff+offset`
  (local-exec). Another's distance from the thread pointer is read from the global offset table (`@gottpoff`, initial-exec)
  into the register that the operation fills, one that the function doesn't use, or one that is pushed and popped around it.
  Nothing it adds changes a flag. A unit without thread-local objects skips the pass.
- **Instructions that C has no operator for (#5994)** are three IR operations, `x86.un`, `x86.bin` and `x86.sys`, whose
  `enum WfOptX86` says which. The scans, counts and swaps, `bzhi` and the prefetches are one machine operation with registers
  like any other (`WF_MOP2_X86`). `cpuid`, `xgetbv` and `cmpxchg16b`, whose registers are fixed, have their operands and
  results in 16 to 40 bytes of the frame, change what a call may change, and put `%rbx` back (`WF_MOP2_X86_SYS`).
  `__builtin_ctz` is `bsf` with the prefix that makes it `tzcnt` where the processor has that: they differ for 0 alone, which
  is undefined. `popcnt` and `lzcnt` need a `-march` that has them; without it a count is sums over pairs, fours and eights.
- **Vectors (#5994, `c_wavefront_opt_b1_vec.c`):** one of 16 bytes is a value in a vector register, the IR's `v128`. One of any
  other size is an aggregate in memory, passed as `-O0` passes it, and an operator computes it in pieces of 16, 8, 4, 2 or 1
  bytes. The operations are two of the IR's, `vec.un` and `vec.bin`, whose `enum WfOptVec` says which instruction, and one
  machine operation (`WF_MOP2_VEC`). They are all baseline x86-64 (SSE2), whatever `-march` says, and what that lacks B1 makes
  of several, as the [generated-code guide's table](wavefront-codegen.md#instructions-outside-baseline-x86-64-5981) has it and for bytes too: products, shifts by
  one count and unsigned comparisons. Division, remainder and a shift by a count for each lane go lane by lane in general
  registers. Signed lanes wrap.
  - A list's lanes are put together in registers, not stored one by one and then loaded as a whole. Constant lanes are one
    constant.
  - A subscript with a constant reads a lane from the register. A variable whose lanes the function assigns to by subscript has
    an object, in parentheses or not, and so has one whose address is taken. A lane that a `_Generic` list with a comma after
    it chooses, `_Generic(0, int: v[0], default: w[0]) = x`, isn't recognized: that function falls back.
  - A cast between a vector and a scalar of its size keeps the bits. `-O0`'s code gets that wrong (#6038).
  - **Builtins:** every one that `-O0`'s lowering knows. One of 16 bytes is an operation of `vec.un` or `vec.bin`, which names an
    instruction outside baseline x86-64 only when the source does (`pshufb128`, `palignr128`, the `sha` ones). One of 32 bytes
    is made of two halves. `sha256rnds2`, whose third operand is `xmm0`, and the ones of 64 bytes are `x86.sys`, on a block
    in memory that has the operands or their addresses. The latter are AVX-512 instructions on `zmm16` to `zmm18` and `k1`,
    which hold nothing across them, since they are calls to K-RA. They load an operand 16 bytes at a time, as copies of an aggregate store it: one load of what
    four stores wrote waits for them (15.6 M waits and 138 M cycles against 1.7 M and 87 M in a loop on Zen 5). A masked load
    doesn't touch the bytes that its mask leaves out.
  - `__builtin_shufflevector` makes each piece of 16 bytes by one load, unpack, `pshufd` or `shufps` where one does, and else
    lane by lane. A lane that may be anything is zero there.
  - Nothing is inlined, so each of `<immintrin.h>`'s functions is still a call.
- **Inline assembly:** the empty template, `cpuid` and `xgetbv`, in the operands' forms that `-O0`'s lowering accepts
  (`wf_sink_asm_cold`). An empty template evaluates its operands in order, ties outputs to inputs and emits no instruction.
  `keep` operations say that it has their values and may use memory, so that nothing is moved across it or left out.
- **Alignment above 16 bytes,** asked for by `aligned`, `_Alignas`, a typedef or a type: the frame stays aligned to 16, and
  the object gets as much room more and an address that is rounded up once.
- **Target:** K-Match has the driver's `isa_mask`. For baseline x86-64 a variable shift takes its count in `%cl`, and there is
  no BMI instruction.

**Gates** (`tools/wavefront/wf_gates_opt.c`, in `wf_gates`' `self`, `ctest`, `sqlite`, `lua`, `musl` and `rad`), all with
`--opt-verify`, and at `-O2` where nothing else is said:

- c-testsuite's 220 programs, SQLite with its shell in both configurations and Lua's five scripts, with `--opt-strict`, at
  `-O1`, `-O2` and `-O3`. `-O1` has no strict aliasing and so code of its own. `-O3`'s objects are `-O2`'s today, and objects
  that are another level's byte for byte aren't run again.
- RAD's five programs with `--opt-strict`, so that no function takes `-O0`'s code, on the eight official tests, whose files must
  be those of clang's build.
- musl's 1,336 units, and its run set against clang's build. 606 of their functions take `-O0`'s code, mostly for inline
  assembly, and `BUSTER_WF_OPT_MUSL_FALLBACKS` has the number.
- `tests/wavefront/opt_exec/verified.c`: valid functions that a verifier once rejected.
- `tests/wavefront/opt_exec/builtins.c`: every vector builtin and shuffles of each kind, at `-march=x86-64` and `-v4`. A part whose
  instructions the processor lacks is left out and named on the last line. A masked load ends at a page that can't be read.
- `tests/wavefront/opt_exec/vectors.c`: vectors of 4 to 64 bytes with every type of lane, at `-march=x86-64`, `-v3` and `-v4`:
  each operator on values at the ends of a lane's range, lists, subscripts, casts, choices, calls, and more vectors than there
  are registers. The value fixtures `vector_*.c` have the operators on values in range.
- A function whose IR needs more room than its tokens suggest.
- Every fixture of `tests/wavefront/values` against clang. `wf_opt_fallbacks` lists the fixtures with functions that fall back
  and how many each has, so a change either way is a change of that table.
- `tests/wavefront/opt_exec/late_refusal.c`: functions refused in the last step, before and after functions that aren't,
  give the object that `--bisect-fn` gives when it keeps them from being optimized. Their `always_inline` calls are expanded
  in both.
- `tests/wavefront/opt_exec/inline_late.c` and the value fixtures `always_inline_c99.c`, `always_inline_needed.c` and
  `always_inline_scope.c`: functions that nothing defines but inline
  ([#6080](https://github.com/buster14a/buster/issues/6080)), at each level and, at `-O2`, with `--bisect-fn` ending after each
  function in turn. The first program calls its functions before it defines them.
- `tests/wavefront/opt_exec/inline.c` and `inline_sizes.c`: [the inliner's programs](#inlined-calls-in-optimized-code-6090).
- `tests/wavefront/opt_exec/abi.c`: 21 aggregates, vectors of 1 to 64 bytes, narrow integers, `__int128`, `long double`, `va_arg` and calls without a
  prototype, between every two of clang `-O0`, clang `-O2`, `buster-wf-cc` and `buster-wf-opt`. Also the address in `rax` of an
  object that is returned in memory (#6145).
- `tests/wavefront/opt_exec/wide_abi.c`: 32- and 64-byte vectors, and aggregates that hold them, between every two of clang,
  gcc, `buster-wf-opt -O0` and `-O2`, for `x86-64-v3` and `x86-64-v4` ([below](#vectors-wider-than-16-bytes-with-an-avx-target-5849)).
  The code of `-O2` must leave clear upper halves at each call that passes no such vector (`-DCLEAN`, #6125).
- `tests/wavefront/opt_exec/wide_local.c`: the same by value within a unit against clang, at `-O0` and `-O2`.
- `tests/wavefront/opt_exec/thread_local.c`: ten types of thread-local object, loaded, stored, stepped, compared, converted
  and pointed to in this unit, another one and a shared library, and the places where an access has no spare register or lies
  beside a comparison, a jump table, stack arguments or `alloca`. It runs in three threads, linked by `buster-ld` and by
  clang's linker with `-no-pie` and `-pie`.
- One of the value fixtures is for this path alone and not in `wf_vl_units`, since `buster-wf-cc` gets what it tests wrong:
  `x86_builtins.c` (#5996), whose operations run with more values alive than there are registers.
  `__builtin_prefetch`'s four hints and the lock of `cmpxchg16b`, which output can't show or shows by luck, are read back from
  the object.
- Every error that `buster-wf-cc` finds in the invalid units of the other suites and of `tests/wavefront/diag/errors.txt`, with
  its message, and what else is held to both drivers
  ([the checks guide](wavefront-checks.md#errors-names-and-references-from-both-drivers-6089)).
- No instruction outside baseline x86-64 for the default target: `wf_opt_baseline` has every mnemonic that may appear, and a
  build for x86-64-v3 must fail the same check. A new mnemonic is added there once it is known to be in the baseline.
  Objects with functions that fall back are checked too, and `buster-wf-cc`'s object of every value fixture
  ([the generated-code guide](wavefront-codegen.md#instructions-outside-baseline-x86-64-5981)). `wf_opt_fallbacks` has the instructions outside it that a fixture's
  source asks for, by mnemonic and count, and how many of them are in functions that `--opt-report` doesn't name.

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
- **Vectors:** an operation on 16 bytes has one to four rows. Those of 32 bytes live in memory still
  ([#6125](https://github.com/buster14a/buster/issues/6125)), so `_mm256_xor_si256` has 21. B1 reads and writes them 16 bytes at a time, and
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
  and 1.35 times the cycles of clang's code, where calls took 1.8 times as many.

  ```sh
  buster-wf-opt -O2 -c tests/wavefront/opt_bench/inline_sort.c -o sort.o && clang sort.o -o sort
  build/wf_bench --reps 21 --pair -- base ./sort-base u64 60 ::: head ./sort u64 60
  ```
- **Random programs:** `wf_opt_diff csmith` and `yarpgen` with `--inline --allow-refusals` make each generated function `always_inline`. Its calls have to
  take its body, or, with Csmith's odd seeds, may do either.

## Values of 32 and 64 bytes in registers (#6125)

The IR's `v256` and `v512` can be in registers: loaded, stored, copied, chosen by `select`, merged by phis and homes, passed and
returned. [The design](../wavefront-vectors.md) has the reasons. There is no arithmetic on them, and **no C source makes one
yet**: C's own vectors of these sizes stay in memory. The generated functions of `wf_opt_b2_test --exec` have them.

- **Features:** a function has what its target allows (`WfOptFunc.isa`), which B1 takes from `-march` and `-m`. The text form has
  it beside the other flags, `[auto, x86-64-v3]`, or as `isa=0x...` where no level is just that. Nothing is printed for baseline
  x86-64. The IR's verifier refuses a value, a parameter or a home of 32 bytes without AVX2, and one of 64 without the AVX-512 of
  `x86-64-v4` (F, BW, CD, DQ, VL). It also refuses a wide argument in a call that may be variadic: an unnamed one goes in
  memory, and the row can't say which those are.
- **Registers:** `zmm16` to `zmm31` are numbers 48 to 63. They are for wide values alone, which take one of them first if the
  function has that AVX-512. Everything else keeps to `zmm0` to `zmm15`.
- **Spill slots** have two sizes: 16 bytes, from `%rbp`, and 32 or 64, that of the function's widest value. B2 gives wide slot J the
  displacement J times that size. K-Emit finds the place (`wf_ke_wide_needs`): right above the outgoing arguments, from
  `%rsp`, which it rounds down to a multiple of the size, or below all else, from `%rbp` and unaligned, if an `alloca` moves
  `%rsp`.
- **A borrowed vector register** is saved whole, in a wide slot, in a function with wide values, whatever it is borrowed for.
- **`vzeroupper`:** a function that writes more than 16 bytes to one of `zmm0` to `zmm15` has one before each call that passes
  nothing wide in a register, also of a library function that K-Emit calls itself, and before each return of nothing wide
  (`wf_ke_clean_uppers`). Its parameters, the results of its calls, borrowed registers and moves on edges count. C functions that
  pass or take a 32- or 64-byte vector in a register get theirs by this rule too.
- **`wf_opt_b2_test --dump-enc`** refuses a function with a wide value by name.

## Vectors wider than 16 bytes with an AVX target (#5849)

With an AVX `-march` or `-mavx`, `buster-wf-opt` passes and returns a 32-byte vector in a `ymm` register, and with AVX-512 a
64-byte one in a `zmm`, as the x86-64 psABI says, and so too a struct or union whose value is one such vector
(`WF_SYSV_WIDE`, `wf_opt_wide_class_cold` in `c_wavefront_opt.c`):

- **The class** comes from every eightbyte of every member. The aggregate takes the register if a vector of its whole size is
  at its start and any other member is `float` or `double` in the first eightbyte or a vector at the start. An integer, a
  pointer, a bit-field or a second element that reaches further puts it in memory. An empty member or an array of no elements
  counts for nothing. A vector of `__int128` is in memory.
- **Arguments:** the first eight, together with the other floating-point ones. What is left over goes in memory at the type's
  alignment. A variadic function's unnamed argument is always in memory, and so `va_arg` reads it from there. A function
  without a prototype gets its arguments in registers.
- **A parameter's address:** a parameter that came in a register gets a slot at a multiple of 16, and one at its type's
  alignment if the function takes its address, by `&` or as an array member's value (`wf_align_wide_params_cold`). That
  realigns the frame as an over-aligned local does, with the same two limits.
- **Without AVX,** or for a 64-byte vector without AVX-512, all of these stay in memory, as with gcc.
- **Optimized code** has the value in memory, as every vector but a 16-byte one (#5994), and moves it to and from the register
  at a call, a parameter and a `ret` (the IR's classes `WF_IR_ABI_VEC32` and `WF_IR_ABI_VEC64`). A packed
  structure of one as a named argument is the exception: a function that passes or takes it falls back.

`buster-wf-cc` ignores `-march` and has none of this code.

clang 23 and gcc 13 disagree with each other in five places. Wavefront does what the psABI says, so a call between its code
and the other compiler's fails there, as one between clang's and gcc's does:

| What | psABI and wavefront | Differs |
| --- | --- | --- |
| a union of a vector and an array of over 16 bytes (`int[8]`) | memory | clang: a register |
| a struct of a vector and an empty member or an array of no elements | a register | clang: memory |
| a variadic function's named vector | a register | clang: memory |
| a 64-byte vector returned without AVX-512, or any wide one without AVX | memory | clang: two or more registers |
| a variadic function's unnamed union of a vector and a shorter member | memory | gcc: a register, and its own `va_arg` crashes gcc |

`opt_exec/wide_abi.c` passes 38 types between every two of clang, gcc and both of `buster-wf-opt`'s paths, and what the first
three rows name between gcc and `buster-wf-opt` alone.

## Differential runs (`wf_opt_diff`, #5524)

`tools/wavefront/wf_opt_diff.c` compares programs from `buster-wf-cc` and from `buster-wf-opt` at `-O1`, `-O2` and `-O3` with
clang's, and names the function that a wrong one is wrong in.

```sh
clang -O2 -Wall -Wextra -Werror tools/wavefront/wf_opt_diff.c -o build/wf_opt_diff
# Csmith's programs for the seeds 1 to 1000 (Ubuntu: apt install csmith libcsmith-dev)
build/wf_opt_diff csmith --seeds 1..1000 --wf-cc build/buster-wf-cc --wf-opt build/buster-wf-opt --objcheck build/wf_objcheck
# YARPGen's, with the generator at the revision below
build/wf_opt_diff yarpgen --seeds 1..1400 --known tests/wavefront/opt_exec/yarpgen_known.tsv --yarpgen BIN --wf-cc build/buster-wf-cc --wf-opt build/buster-wf-opt --objcheck build/wf_objcheck
build/wf_opt_diff units --wf-opt build/buster-wf-opt a.c b.c    # given programs
# A unit of a larger program: COMMAND ends with 0 when the program with the object $OBJECT is right
build/wf_opt_diff bisect --wf-opt build/buster-wf-opt --test './check.sh "$OBJECT"' -- -O2 -c unit.c
build/wf_opt_diff self-test --wf-opt build/buster-wf-opt
```

- **An answer** is a program's exit status and what it prints. clang's at `-O2` and `-O0` must agree and come within a second,
  or the program is left out and counted: about one in seven of Csmith's never ends. YARPGen's always end, and get 5 seconds. A run that compares fewer than half of
  its programs fails.
- **`buster-wf-opt`** has `--opt-strict` and `--opt-verify`, so a function that takes `-O0`'s code or that a verifier rejects is
  a failure too. A level whose object is another level's isn't run again.
- **`--objcheck BIN`** also puts each object through [the object checker](wavefront-checks.md#the-object-checker-wf_objcheck-5837). Together with
  `--opt-verify` that is the optimizing path's certificate (`wf_opt_cert` in #5524): the allocation against the IR, then the
  object's bytes.
- **A wrong program** first goes through clang's sanitizers, and is left out if one stops it.
- **The search** runs the program with the first K functions optimized and the rest from `-O0`'s lowering, and halves the range:
  at most `ceil(log2(functions))` programs, after one with nothing optimized and one with everything. It names the function
  whose optimized code is wrong, or, when the program is right only with everything optimized, whose code from `-O0` is. The
  report says whether that function alone makes the difference.
- **`--known FILE`** lists failures that have an issue: `CASE TAB COMPILER TAB RESULT TAB #ISSUE`, the result being how the
  report's text begins (`wrong: it prints something else`, `malformed: callee-saved: func_1`). A failure that isn't listed
  fails the run. So does a listed one that is right, that fails in another way, or whose program is left out or isn't in the
  run. A fix removes its lines.
- **Csmith's options** go by the seed (`diff_csmith_sets`), so that a range of seeds covers floats, deep expressions, many
  inline functions, builtins and programs without volatile objects.
- **YARPGen** (#6036) is pinned at `1adb290f453505838f3aa33dc571f292b0c1810f` of `intel/yarpgen`, the revision of the
  [earlier campaigns](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/typed-interpreter-176-2026-11-05),
  and gets `--std=c --out-dir=. --check-algo=hash --seed=N`. Ubuntu has no package of it, so `--yarpgen` names a build. It writes
  `init.h`, `func.c` and `driver.c`. `case.c` includes `func.c` and then `driver.c`, so a program is one unit, and the search
  for a wrong function covers both files. The self-test runs the mode with a script in the generator's place. No gate runs it.
  Its seeds are also Csmith's, so its known failures have a list of their own, `opt_exec/yarpgen_known.tsv`, for the seeds 1 to 1400.
  Build it with `cmake -DCMAKE_CXX_COMPILER=g++`: clang 23 has a warning that its `-Werror` stops at. Those seeds took 14 minutes
  on 4 CPUs: 1,123 are compared, of which 1,097 are right at every level, 26 are refused as listed and none is wrong. The other
  277 have more data than clang links in the small code model ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-opt-yarpgen-6036-2026-12-22)).
- **A generated program is always new.** With `--dir`, a seed's files from an earlier run are removed before it is generated again.
- **`--dir DIR`** keeps the files of a failed program: the source as `case.c`, each compiler's object, output and messages.

`self-test`, in `wf_gates`' `self` gate, plants faults: a wrapper damages one function's code in the object, only if
that function was optimized. The search has to name each one's function in time, for 1 to 100 functions.

**The `csmith` gate** (`wf_gates --only csmith`) runs the seeds 1 to 160 with `tests/wavefront/opt_exec/csmith_known.tsv`, about a
minute on four CPUs. The merge queue has it in `t1`. New seeds find new faults: run other ranges after a change to B1, B2 or
K-Emit.
