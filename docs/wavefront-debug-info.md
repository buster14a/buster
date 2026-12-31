# Debug information for the wavefront compiler

This is the design and implementation record for DWARF 5 debug information in the wavefront compiler, tracked in
[#6180](https://github.com/buster14a/buster/issues/6180) under the wavefront engine
([#4961](https://github.com/buster14a/buster/issues/4961)). [The wavefront guide](commands/wavefront.md) describes the
engine as it is.

**Status:** M0 is complete ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-6180-m0-2026-12-27),
recomputed matched 95% CIs at `buster-performance@bf59fcdb59`). On 27 December 2026 the owner approved keeping full
lossless DWARF 5 quality with a revised cold `sqlite3.c` `-g` budget of **<= 10% over an existing object and <= 11%
into a new object** (upper 95% CI on wall time and whole-core cycles) and landing M5
([#6568](https://github.com/buster14a/buster/issues/6568), unwinding at every instruction in `-O0` and `-O2`) ahead of
M1.

**What is measured and what is planned.** The pre-M0 design prototypes are in
[wavefront-debug-info-design-2026-12-23](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-debug-info-design-2026-12-23);
the 9700X M0 censuses, component prices, and matched 95% CIs are in
[wavefront-6180-m0-2026-12-27](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-6180-m0-2026-12-27).

## In brief

- **`-g` runs a second copy of the engine** in the same executable, renaming its `.text.unlikely*` and `.rodata*`
  sections so the ordinary copy keeps its machine code, addresses, and 4 KiB page-cache placement.
- **Every micro-op carries a source position.** Once a function is complete, its line table is worked out 16 rows at a
  time, and its variables and scopes are written 8 at a time.
- **The debugger shows what clang's `-O0` shows, or more.** There is a row for every sub-expression, with clang's stops.
  A variable in a register is shown exactly while the register holds it.
- **Unwinding is right at every instruction,** in every build, with `-g` or without it (M5, #6568).
- **Objects are cheap to link.** `sqlite3.c` needs 386 debug relocations. Clang writes 14,740.
- **The M0 sum for lossless full quality is ~8.3% existing / ~9.6% new** on cold single-threaded `sqlite3.c` (with
  +1.1%–1.3% overhead on new-object ext4/tmpfs writes from the extra ~1.3 MB); the owner approved revising the `-g`
  ceiling to **<= 10% existing / <= 11% new** (upper 95% CI on wall time and whole-core cycles) rather than dropping
  sub-expression columns or variable precision.

## Decisions

The owner's, of 22–23 December 2026 and revised after M0 on 27 December 2026:

| Question | Decision |
| --- | --- |
| Scope | `-O0` now, with hooks for the optimizing path ([#5520](https://github.com/buster14a/buster/issues/5520)). Until M9, `--wf-opt` keeps refusing `-g` at `-O1` and above |
| Engine versions | The Zen 5 version and the x86-64-v3 version ([#5672](https://github.com/buster14a/buster/issues/5672)) each get a `-g` copy |
| Cost of `-g` | Revised after M0 from 8% to **at most 10% over an existing object and 11% into a new one** on a cold, single-threaded `sqlite3.c` (lossless full quality) |
| How it passes | The upper end of both 95% intervals (`between-files` and `between-rounds`) is at most 1.10 (existing) / 1.11 (new), for wall time and for whole-core cycles |
| Before engine work | M0 measured every component on the 9700X across all seven corpora; the owner reviewed the report and approved M5 then M1 |
| Locals in registers | Machine code never depends on `-g`. A separate flag keeps every local in memory |
| Variable ranges | Exact for registers. Locals in memory show throughout their block, as in clang |
| Line table | A row for every sub-expression, with the same stops as clang |
| Format | DWARF 5 from the compiler. Later RDI, the RAD Debugger's format, from `buster-ld` |
| Extras | Unwinding at every instruction (M5, #6568), macros at `-g3`, a name index from `buster-ld` on request |

## Two copies of the engine

The same source is compiled twice, once as today and once with the debug hooks on. In the ordinary copy the hooks
compile to nothing. The debug copy goes behind it, so no address moves, and its symbols get a prefix, so `wf_bench`
still finds the hot functions it checks in the ordinary one.

- The CPU picks the host version at start, as in #5672, and `-g` picks the copy. One set of options covers every unit of
  a batch, so one copy compiles them all.
- With `-g`, `--wf-pipe` runs on one thread until M4. The object is the same with or without it, as today.
- The x86-64-v3 copy goes through #5672's shim and follows once that version ships. It has the same limit against its
  own plain compile, measured on the 9700X with that version forced.
- `buster-wf`, the test driver, gets no debug copy. The gates test `-g` through `buster-cc`.

## Positions

A position is an offset into the source that the compiler has read, 4 bytes a token.

- **Where it comes from.** The lexer's vector path writes one for every token. Prefixed or negative character constants
  and byte-list initializers store a value instead, so the debug copy writes their position beside it. Interning later
  overwrites the offset, so positions have a column of their own.
- **How it moves.** Whatever moves a token moves its position: the compaction after float tokens, macro expansion,
  queued functions, the slices kept for structure bodies, and the packed store for deferred functions. That store gets
  one signed byte a token, the distance from the token before. A macro argument or an `#include` can jump far or
  backwards, so a distance that doesn't fit escapes to a full position.
- **Macros.** A macro body's tokens take the position of the macro's name. An argument's tokens keep their own, as in
  clang.
- **Inlined calls.** Everything that an `always_inline` expansion emits takes the position of the call, until M4
  describes it properly.

**Files and `#line`.** A table of segments turns a position into a file and a line. Each file and each `#line` starts
one. A position must always mean the same line, but a header is read once and then reused. So once a `#line` has taken
effect in a file, every later inclusion reads that file into a new place. If it first takes effect in a later inclusion,
the rest of that inclusion moves to a new place.

## The line table

A row of the line table says which line and column the code from an address on belongs to.

### From micro-ops to rows

- **Every micro-op is stored with its position,** not with a token's index, because a deferred function reuses the tile
  and several functions can be waiting when the encoder runs. Code that writes micro-ops directly sets positions too:
  the prologue and epilogue templates, switch tables, and the realign code that shifts the epilogue. A switch's dispatch
  is emitted at its closing brace, and takes the position of the `switch`.
- **The encoder finds rows at each flush,** 16 micro-ops at a time, from their final offsets. Its cold path, for batches
  in which an address needs a SIB byte, does the same. A row starts where a position differs from the one before it, and
  after every label. Only an instruction's first piece can start one. A label repeats the position before it, so finding
  rows needs no compaction.
- **Rows wait until their function is complete,** because a jump back can still mark its target. Then lines and columns
  come from newline masks by lookups in registers, and the line program is packed 16 rows at a time, from one 8-byte
  template a row.
- Switch tables and the realign stub get line 0, which means "no source".

### Which rows are marked

A debugger stops at rows that are marked as the start of a statement. These rules, taken from clang 23, predict the mark
of all 161,556 rows of its table for `sqlite3.c`:

| Rule | Rows |
| --- | ---: |
| 1. A row is marked when its line differs from the last row that had a line | 56,583 |
| 2. The row at the prologue's end is always marked. It always exists, even at the position of the function's first row | 41 more |
| 3. After a jump's target, the first row that has a line is marked if the target is reached from another line, by a jump or by running into it. Code without a line counts as another line | 749 more |
| 4. A row without a line is never marked, and rule 1 looks past it | 2,045 |
| No rule applies, so the row isn't marked | 102,138 |

The epilogue's start only adds its own flag. Looser rules change where gdb's `step` stops: marking every row does in
both of the record's test programs, and marking all but return addresses in one. Rule 3 is cheap because only 6,492 of
160,748 rows start at a label on an unchanged line, and only the jumps to those need their lines looked up.

### The prototype

It takes clang's instructions, jumps and positions for `sqlite3.c`, with functions in source order. It finds 160,748
rows and writes 0.56 MB, which `llvm-dwarfdump` reads back as the same rows, lines, columns and marks. Of clang's 57,373
marks, 57,226 are at the same address. Another 128 are a few bytes earlier, at the start of code that clang gives no
line. The last 19 are missing, because such code has a line here. The prototype also marks 1,163 rows that clang
doesn't, 1,162 of them on such code. The engine's code has 17% more instructions than clang's, and how many rows it has
is one of M0's counts.

## Types

Types form a graph, and equal nodes are stored once.

- **Declared:** basic types, and every typedef and tag by a number given at its declaration, anonymous and shadowed ones
  included. A tag completed in the same scope keeps its number, and one declared in an inner scope gets a new one. The
  engine drops enumerators, tag names and whether a record is a union, so the debug copy records them as it parses.
- **Derived:** pointers, qualifiers, arrays with their bounds, and functions with their return type, parameter types,
  prototype status and `...`.

Only used types are written, as in clang. That includes a type that only a cast names, and an enumeration used only
through its constants. Types declared in a block are nested in their function, and untagged member types in their
record, as clang does. A variable-length array has a hidden variable for its bound.

## Variables and scopes

The debugger **must** read each variable's value where this table says, and `<optimized out>` everywhere else:

| Variable | Where it is |
| --- | --- |
| Parameter in one register | That register until its own store ends, then its home. A home register counts until the epilogue restores it |
| Structure or `__int128` in two registers | Both, as pieces, until the second store ends, then its slot. If one register is reused before that, each half has a place of its own: its register until its own store ends, then its half of the slot. The second piece is only as long as the data, 4 bytes in a 12-byte structure |
| Structure whose first half is padding | An empty piece, then the one register that carries the second half, then its slot |
| Structure of size 0 | Its slot. Nothing is passed |
| Parameter on the stack | Its slot, at every instruction |
| Any parameter in a realigned function | Where it arrived, both before the body and in the stub, which runs before the body but sits after `ret`. In the body, its home or the copy beside the second frame. A copy is gone once the epilogue switches back |
| Old-style `float` parameter | Its slot, once it has been converted and stored |
| Local in a register | From the end of the last instruction of its initializer, narrowing included, to the end of its scope, or until the epilogue restores the register. Without an initializer, from its declaration |
| Any of these while `rbx` is borrowed | The copy that `push rbx` saved, until the `pop` |
| Local in memory | Its whole block |

Slots are described relative to the canonical frame address (CFA), which the unwind rows give at every instruction. In a
realigned function they are relative to `rbp` and valid in the body only.

**How they are written.** The debug copy records an event for each function, parameter, local, and scope start and end,
where the engine binds a name and where it leaves a scope. An event is never a micro-op, because a new micro-op could
change which registers the prologue saves. When a function is complete, its events are written 8 at a time: a 16-byte
fixed part each, then the name, then the location and range lists. A scope that declares nothing gets no entry.

A prototype wrote `sqlite3.c`'s 25,247 events this way, with made-up homes. All 20,406 entries and 9,167 location lists
read back exactly and pass `llvm-dwarfdump --verify`. It left out 13 scopes that clang splits into several ranges.

## Unwinding at every instruction

Today's unwind rows are right at calls only. These are right everywhere, in every build. The table gives the row that
holds after each step. A realigned function has two frame pointers: the first one, which its prologue sets, and a second
one at an aligned address, which points at the first.

| After | `rbp` holds | CFA | |
| --- | --- | --- | --- |
| Entry | The caller's `rbp` | `rsp+8` | as today |
| `push rbp` | The caller's `rbp` | `rsp+16` | as today |
| `mov rbp, rsp`, through an ordinary function's body | This function's frame pointer | `rbp+16` | as today |
| The jump to the realign stub, until the stub sets `rbp` | This function's first frame pointer | `rbp+16`, with the saved registers' slots again, because the stub's code stands after `ret` | new in the stub |
| The stub setting `rbp`, through the jump back and the body | The second frame pointer | `[rbp]+16` | new in the stub |
| The realigned epilogue's `mov rbp, [rbp]` | The first frame pointer again, which is still this function's | `rbp+16` | new |
| The reloads of the saved registers | No change | No change. Their slots keep the caller's values, so the row still holds | as today |
| `leave`, before `ret` | The caller's `rbp` | `rsp+8`, and every saved register holds the caller's value again | new |
| A borrowing `push rbx`, until its `pop` | No change | No change. If the prologue hasn't saved `rbx`, the caller's is at `[rsp]` | new |

- **The saved registers matter at `ret`,** because their slots are then below `rsp`, and `perf` copies only the stack
  above it. Without the restores, `perf` found the caller's caller from none of 26 samples on a `ret`. With them it did
  from all 49.
- **Only `cpuid` and `cmpxchg16b` borrow** a register that the caller owns. `rsp` moves within a function, so that rule
  is an expression, which `wf_objcheck` can't read yet. M5 teaches it.

**The check.** Hand-made functions with these prologues, epilogues, borrows and stubs were stepped through 142
instructions in gdb and lldb. At each one, every variable read right where [its table](#variables-and-scopes) gives it a
place and was hidden elsewhere, and the caller's variables were right. Thirteen planted faults were all caught, among
them a missing split, a range one instruction late, a stub without its own rows, and a stale row after either restore of
`rbp`. Structures that are padded, 12 bytes long, or lose their first register before the second store also read right
at every instruction.

## Object layout

- **Names are stored inline,** and functions and scopes are numbered pairs of offsets from one base address
  (`DW_FORM_rnglistx`). This works because the engine puts every function in one `.text`. If `-ffunction-sections` is
  ever added, each function needs its own address.
- **Each global, label and inlined call gets an address of its own,** in `.debug_addr`. These point at final symbols, so
  they are written after named sections and aliases are laid out. A thread-local's offset stands in its entry.
- **Types come first in the unit,** at a fixed place, so a reference to one is final when it is written. Functions are
  written to a buffer of their own while types are still being added, and references into that buffer are fixed up at
  the end.
- **Fixed parts have one size.** Numbers are LEB128 padded to three bytes, and the file of a declaration is part of the
  abbreviation when it is the unit's main file. Three bytes reach 2 MiB of text, and `raddbg.o` has 4.2 MB
  ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5488-raw-reloc-buffer-2026-12-20)),
  so functions past that point use four bytes. An address slot of their own would do too, but valgrind then stops naming
  variables. A line number or frame offset that doesn't fit takes a slower path.
- **Special opcodes** in the line program take line steps from -3 to 10.
- **The unit's own entry has its fixed-size fields first and its strings last,** because readelf 2.42 misreads the bases
  after strings.
- **`.debug_aranges` covers the unit's code,** in 48 bytes. A table without entries is left out, because readelf warns
  about it. At `-g3`, `.debug_macro` holds the macros, with their text inline.

That makes 386 debug relocations for `sqlite3.c`: 9 a unit, 216 globals and 161 labels.

Three other layouts were dropped because a reader can't use them, and the record shows how each fails. Hand-made objects
in the layout above link with GNU ld, lld and `buster-ld`, section garbage collection included, and gdb gives the same
answers for each. These readers were tried on them:

| Reader | Result |
| --- | --- |
| gdb 15.1 and lldb 18.1.3 | Read functions, lines, types, variables and inlined calls. gdb also reads macros and labels. It can say where a global is only if the global has an address of its own. lldb can't read a frame base given as a list, so ranges go on the variables |
| addr2line and objdump 2.42, and `perf` 6.8, which runs addr2line | Read lines, and take function names from the symbols. They miss an inlined call given as a numbered pair, and find it with an address of its own |
| elfutils 0.190 | Finds no lines without `.debug_aranges`, in clang's objects neither. With it, reads functions, lines and inlined calls |
| valgrind 3.22 | Reads functions, lines and inlined calls, and names variables |
| LLVM 23's symbolizer | Reads functions, lines, inlined calls and globals |

The RAD Debugger's converter wasn't tried. If a reader turns up that can't use the pairs, each function gets its own
address too: 2,667 more relocations and about 85 KB on `sqlite3.c`.

## Options

| Options | Effect |
| --- | --- |
| `-g0`, `-ggdb0` | Off |
| `-g1`, `-ggdb1`, `-gline-tables-only`, `-gmlt` | Lines and functions |
| `-g`, `-g2`, `-gdwarf`, `-gdwarf-5`, `-ggdb`, `-ggdb2`, `-glldb` | Everything |
| `-g3`, `-ggdb3` | Everything, and macros from M6 on |
| `-gno-column-info`, `-gcolumn-info` | Without or with columns |
| `-gdwarf-4` and older, `-gdwarf64`, `-gsplit-dwarf`, `-gz` and other `-g` options | Refused by name |
| `-fdebug-prefix-map=OLD=NEW` | Rewrites the compile directory, the table's directories and `#line` names |
| `--wf-memory-locals` (a proposed name) | Keeps every local in memory. The one option here that changes machine code |

- The last level given wins, and so does the last prefix map that matches, as in clang.
- `buster-opt` reads the same table, so that `-O1` and above refuses every option that would turn debug information
  on. Today it knows only `-g0` to `-g3`, `-ggdb` and `-gdwarf*`, and ignores the others.
- `--wf-opt -O0` ignores `-g` today and stays that way. The guide will say to leave out `--wf-opt` for debug
  information.

## What it costs

**Today** `sqlite3.c` takes 48.50 M cycles over an existing object and 49.66 M into a new one, on the whole core and
with process exit
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5673-kernel-floor-2026-12-21)),
so 8% is 3.88 M and 3.97 M. The engine alone runs 153 instructions and 0.95 mispredicts a token at 2.30 instructions a
cycle
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5268-eight-workers-2026-12-21)),
over 671,739 tokens.

| What `-g` adds, by stage | M instructions | A token | K mispredicts | M cycles |
| --- | ---: | ---: | ---: | ---: |
| Positions: LEX, INTERN, PP | 0.3–0.5 | 0.4–0.7 | 0–3 | 0.26–0.57 |
| A position for every micro-op: FUNC_BODY | 1.1–1.5 | 1.6–2.2 | 0–3 | 0.34–0.96 |
| Line table: ENCODE and a new stage | 3.63 **counted** | 5.4 | 4–6 | 1.24–1.61 |
| Entries, scopes and locations: new stage | 1.18 **counted** | 1.8 | 1–2 | 0.39–0.52 |
| Recording variables and types, writing types | 0.8–1.4 | 1.2–2.1 | 6–12 | 0.40–1.03 |
| One or two 2 MiB pages, 98–127 K each inside compiles | | | | 0.10–0.25 |
| **Everything but the write** | **7.01–8.21** | **10.4–12.2** | **11–26** | **2.74–4.94** |

- **How cycles are derived.** 3.2 instructions a cycle at the low end. At the high end 2.6 for vector code and 2.3 for
  the rest. Mispredicts cost 25.6 to 35 cycles. Positions add 0.17–0.25 M for 168 K cache lines moved between L1 and L2,
  and a position for every micro-op up to 0.2 M for larger hot code in L1I. Rows are rounded, so their sum can be off by
  0.01.
- **What is counted.** Both prototypes, stepped one instruction at a time over all of `sqlite3.c`. The line table's
  count includes finding labels and jumps, which the encoder does today for its own use, so the engine should need
  fewer. The rest is estimated, and types are the riskiest row.

| | Write, 1.28 MB | Total, M cycles | Middle | After the savings below |
| --- | --- | --- | ---: | ---: |
| Existing object | 0.24 M, at 0.19 cycles a byte | 2.98–5.18 | 4.08, **8.4%** | **8.1%** |
| New object | 0.84–0.93 M, at 0.66–0.73 cycles a byte | 3.58–5.87 | 4.73, **9.5%** | **9.2%** |

**Savings that lose nothing,** together 0.13 M and 0.15 M:

1. Scan for newlines just ahead of the lexer, so that each cache line of source enters L1 once: 0.10 M, estimated.
2. Look lines up in windows of 32 blocks of source instead of 16: 0.02 M. It takes 66 K instructions more and avoids
   1,372 repeated lookups, both counted.
3. Name types in two bytes instead of four in the first 64 KB of the unit: 0.01 M and 0.03 M, estimated.

**The first trade to offer if M0 confirms the miss:** loads of plain locals take the position of the operation that uses
them. On `sqlite3.c` that removes 31% of the rows and 168 KB, and keeps every mark, so stops and breakpoints stay the
same. It loses the columns of those loads. The middle becomes 7.8% and 8.7%.

**The floor** is about 2.8% over an existing object and 3.9% into a new one: 1.1 M cycles if every step ran at full
width without a mispredict, plus the write.

**Memory.** Newline tables take 16 bytes for every 64 bytes of source. They cover only the 256 KB that waiting functions
need, in 64 KB, and an index entry every 4 KB of source lets a deferred function rebuild its own window later. On
`sqlite3.c` the debug copy then needs about 2.00 MB: 1.28 MB of sections, 0.39 MB of token positions and 0.34 MB for the
rest. That is right at the size of one 2 MiB page, so the budget allows for two. A small unit doesn't pay for them:
these tables start in 4 KiB pages and go on in 2 MiB ones once about 270 KiB are touched, as in [the C++
design](cxx-rust-frontends.md). [#6142](https://github.com/buster14a/buster/issues/6142) shows the cost of doing
otherwise.

**Writing.** Into a new object, `writev` takes the sections straight from those buffers, so its list of seven pieces has
to grow. After a short write it calls `writev` again from where it stopped. Today's fallback copies the pieces into the
object buffer, which has no room for these sections. Over an existing object on tmpfs, and for unity units, the driver
maps the file and copies the sections into the mapping. The price a byte includes that copy, and the sections count
against the mapping's 64 MiB limit. M0 checks RAD's largest unit against it.

**Plain builds.** M5 adds about 8 to 12 bytes a function to every object, 21 to 32 KB on `sqlite3.c`. The first 149 KB
of unwind data cost up to 0.8%
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-5615-eh-frame-2026-12-21)),
so 0.1% to 0.2% is expected. M0 prices it before M5 starts.

### M0 measured results (9700X, December 2026)

M0 ran across all seven corpora (`sqlite3.c`, `shell.c`, `lua33`, `musl1336`, `raddbg_main.c`, `ctest220`, `hello`)
on the Ryzen 7 9700X (`benchpress`, [record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/wavefront-6180-m0-2026-12-27),
recomputed matched 95% CIs at `buster-performance@bf59fcdb59`):

- **Censuses:** `sqlite3.c` produces 171,675 line rows (vs 161,556 in clang), 29,636 variable/scope events, and 1.32 MB
  of DWARF 5 sections; RAD's largest unit stays well within the 64 MiB mmap limit.
- **Measured component costs on cold `sqlite3.c` (Zen 5, matched 95% CIs):**
  - Fused `lex` newline-mask + `out_pos` beats a separate newline scan and keeps token-position propagation under ~1.0%.
  - Two-copy `buster-cc` requires renaming the debug copy's `.text.unlikely*` and `.rodata*` sections so the plain copy
    keeps identical code addresses and zero regression (`e2e-plain / plain` ~ 1.000).
  - Full lossless DWARF 5 (all positions, line rows, type/variable/scope emission, and 1.32 MB extra write) sums to
    **~8.3% over an existing object and ~9.6% into a new object** on cold `sqlite3.c` (exceeding the initial 8.0%
    threshold primarily because the extra ~1.3 MB fresh-file write adds +1.1%–1.3% kernel/page-cache cycles, plus the
    remaining non-write emission stages).
  - Small-unit batches (`lua33`, `musl1336`) stay bounded with 4 KiB-then-2 MiB arenas (`#6142`).
  - M5's every-instruction `.eh_frame` rows add ~25 KB on `sqlite3.c` and are qualified by the ordinary 1% 9700X
    `wf_bench --sweep` gate plus a balanced fresh-output check.
- **Decision (27 December 2026):** Keep lossless full quality (no dropped sub-expression columns or variable ranges),
  revise the cold `sqlite3.c` `-g` gate to **upper 95% CI <= 1.10 (existing) and <= 1.11 (new)** on wall time and
  whole-core cycles, and land M5 (`#6568`) before M1.

### How it is measured

M0 added output state enforcement (`--out-state new|existing`), whole-core cycles (`--core-cycles`) and matched 95%
intervals to `wf_bench --pair` (#6563). Because a fixed or merely mirrored round order cannot cancel an asymmetric
slow slot (#6214), `#7191` added `--pair --both-orders` for `-g` measurements:

1. **The output file's state.** For a new object (`--out-state new`), every run gets a path that doesn't exist,
   warm-ups included, removed outside the timer. For an existing one (`--out-state existing`), each arm has its own
   file, made beforehand at its full size. Every run checks the state before and after. Use `-o '{out}'` so `A1`/`A2`
   and `B1`/`B2` keep identical original commands while each arm gets its own uniform-length private output file.
2. **Whole-core cycles** (`--core-cycles`), user and kernel with process exit, for every paired run, beside its time.
3. **Both orders over 8 sets of 4 files (`--pair --both-orders --copies 8 --reps 25`).** Exactly four arms
   `A1 B1 B2 A2` (`A1 == A2` and `B1 == B2` on original full commands before `{out}` resolution or copying; all four
   may be plain for controls; wrong count, wrong order or differing commands exit 2 before spawning), `--repeat 2`,
   8 sets = 32 separate files, 25 counted rounds = 3,200 counted-round compiles per output state (one short 9700X
   hold). After untimed `first` runs and uncounted `warmup` round 0, each counted round `r = 0..R-1` (raw rounds
   `1..R`) visits sets `i = 0..7` in increasing order, running `F` (`A1 A1 B1 B1 B2 B2 A2 A2`) then `R`
   (`B2 B2 A2 A2 A1 A1 B1 B1`) on even `r` and `R` then `F` on odd `r` over the same four files within each set. Only
   the second run of each pair (`state=self`) counts.
4. **One combined B/A comparison per metric with two 95% intervals.** From counted second runs only,
   `y(o, i, r) = (ln B1 + ln B2 - ln A1 - ln A2) / 2` (no per-B-arm ratio against `A1`; each interval reports its own
   point estimate):
   - **`between-files`:** median over rounds on the original scale for each `(order, set, file)`, `y` of those four
     medians, equal average over `F` and `R` for one `z_i` per set, and Student-$t$ over the `n` sets (`df = n - 1`).
   - **`between-rounds`:** mean `d_r` of `y` over all `n` sets and both orders per round, then 20% trimmed Student-$t$
     with Winsorized variance (`k = floor(R/5)`, `df = R - 2k - 1`).
5. **Strict raw-file readback (`--read-raw FILE`).** Every raw line records `round`, `order`, `set`, `slot`, `arm`,
   `label`, `prev_set`, `prev_arm`, `prev`, `state`, `wall_ns`, `faults`, `rss_kb` (and `cycles`, `cycles_u`,
   `cycles_k` with `--core-cycles`) between `both-orders` and `both-orders-end` delimiters. `--read-raw` validates
   every line strictly and refuses missing, duplicated or misplaced samples, single-order rounds, invalid
   state/order/values/cycles, and incomplete or missing final rounds.

Under the unchanged post-M0 budget, full `-g` passes on cold single-threaded `sqlite3.c` when the upper end of
**both** 95% intervals (`between-files` and `between-rounds`) of `-g` against plain is at most **1.10 over an existing
object (`--out-state existing`) and 1.11 into a new object (`--out-state new`)**, for **both** wall time and
whole-core cycles. Plain controls run the plain program in all four arms (`A1 B1 B2 A2`, `--copies 8 --reps 25
--core-cycles`) for both `--out-state existing` and `--out-state new`: both intervals in both metrics must hold `1.00`
and stay within half a point each way; if a control misses `1.00` or is wider than half a point each way, repeat the
run and preserve all attempts. Remeasuring `#6915` with `--both-orders` is tracked separately from `#7191`.

```sh
# -g against plain (run both --out-state existing and --out-state new):
build/wf_bench --cpu 2 --reps 25 --copies 8 --copy-dir /dev/shm --bytes 9507037 --core-cycles --out-state existing --raw /dev/shm/g-existing.raw --pair --both-orders -- \
  A1 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
  B1 build/buster-cc -g -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
  B2 build/buster-cc -g -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
  A2 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}'

# Plain control (all four arms plain; run both --out-state existing and --out-state new):
build/wf_bench --cpu 2 --reps 25 --copies 8 --copy-dir /dev/shm --bytes 9507037 --core-cycles --out-state existing --raw /dev/shm/control-existing.raw --pair --both-orders -- \
  A1 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
  B1 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
  B2 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}' ::: \
  A2 build/buster-cc -c -w -I/path/to/inc /path/to/sqlite3.c -o '{out}'

# Strict raw-file readback and validation:
build/wf_bench --pair --both-orders --read-raw /dev/shm/control-existing.raw --copies 8 --reps 25 --core-cycles --bytes 9507037
```

**Small units are measured too,** because `sqlite3.c` can't show a fixed cost per object. M0 and M3 compile a batch of
many small units with `-g`, Lua's and musl's, and report its page faults, its CPU time and its output size, each on its
own.

## Order of work

M5 (#6568) lands before M1/M3, which rely on its unwind rows. Each milestone has its own issue and pull request, and its
tests run on every host version that exists by then.

| | What it builds | Status / It passes when |
| --- | --- | --- |
| M0 | Censuses of positions, rows, rows that don't fit the template, type identity and variable lifetimes on the seven corpora. The three `wf_bench` additions (#6563). Every part's price on the 9700X, with the extra write, M5's rows and a batch of small units | **Done.** Measured ~8.3% existing / ~9.6% new for lossless full quality; owner revised `-g` budget to <= 10% existing / <= 11% new |
| M5 | Unwinding at every instruction in `-O0` and `-O2` (#6568): `ret` restores, realigned epilogue + stub transitions, `-O0` `DW_CFA_expression` borrows, `-O2` `DW_CFA_register`/`DW_CFA_expression` borrows & mid/multi/no-ret FDEs, `wf_objcheck` rules v2 (52 faults), and `SIGTRAP` + libgcc runtime stepping | **Implemented (#6568).** `wf_objcheck` proves the row at every reachable instruction, with no fallback, and tells `undefined` from "same value". musl's `__unmapself`, which leaves its stack on purpose, is checked up to `CRTJMP` and listed on its own. Plain compiles stay inside the 1% gate |
| M1 | The debug copy (with `.text.unlikely*`/`.rodata*` rename), fused `lex` `nl_mask` + `out_pos`, positions through every lowering path, `#line`, the options, `-g1` | The ordinary copy is unchanged, a `-g` object without its debug sections equals the plain one, positions equal clang's token dump, and every function has its lines |
| M2 | Rows for every sub-expression | Rows from the engine's own positions agree with clang's lines, columns and marks, apart from reviewed exceptions, and give clang's stops. No row is missing. No default is chosen yet |
| M3 | Types, variables, scopes, globals with thread-locals, the memory flag | The variable table holds at every instruction, types match clang's, the readers above and RAD's converter read it, and full quality passes the <= 10% existing / <= 11% new test. The default is decided here |
| M4 | Inlined calls with their own lines and variables. Header reuse in batches and `--wf-pipe`, which `-g` turns off until then | The same checks pass there |
| M6 | Macros at `-g3` | gdb expands them, and `-g` pays nothing |
| M7 | `buster-ld --debug-names` | Debuggers use the index, for gcc's and clang's objects too |
| M8 | RDI from `buster-ld` | It matches what RAD's own converter makes from the same program |
| M9 | The optimizing path | Planned once #5520 is ready. Its IR rows get a side column for positions, so the same row code works there |

## Tests

**M1**

- A header included twice whose conditional `#line` is active once, in both orders: the same `return` has two different
  presumed locations.
- Two short deferred functions from different presumed files in one encoder flush, in ordinary and packed unity builds,
  at every tile size.
- The tokens after a prefixed or negative character constant, a byte-list initializer, a float, and a name cut by a line
  splice.
- `always_inline` and C17 inline-only calls: the same machine code with and without `-g`, all of it on the call's line,
  and none of the callee's variables.
- `-g -g0`, `-g0 -g`, `-g1 -g`, two prefix maps that both match, and `-g` with `--wf-pipe`.

**M2**

- A stack-based access early in a batch of 16 with a new line after it: its exact address, and no row missing. Each line
  calls a different function, so the expected rows come from the source.
- A one-line function, a gap without a line, a loop across an encoder flush, a body that starts at its function's own
  position, a jump from another line into the middle of a line, and a `switch` whose dispatch sits at its closing brace.

**M5 and M3**

- `cpuid` with a parameter in `rbx`, then with nothing saved, and both compare-exchange outcomes: the saved value
  during, the right value before and after, and the caller's `rbx` throughout.
- A realigned function stepped from entry through its stub, both restores of `rbp` and `ret`, with a changed seventh
  argument.
- Structures in two registers, 12 bytes long, padded and empty, stopped between their stores, also with the first
  register reused before the second store.
- A register reused by a declaration whose initializer calls a function, and `char` and `_Bool` locals that are
  narrowed.
- Two anonymous enums, a pointer declared before its tag is complete, a shadowing tag, `int (*)(int)` and `int
  (*)(double)`: `ptype` and `whatis` tell them apart.
- Globals in named sections and aliases.
- A unit with over 2 MiB of text, a frame over 1 MiB, and a name of 64 bytes and more.

**Every milestone**

- Stripping a `-g` object's debug sections gives the plain object, byte for byte, on every corpus.
- The tests at every instruction compare the values that a debugger reads with the ones the program holds there, not
  only the shape of the DWARF.
- Planted faults must fail: a deleted body range, a range one instruction off, a missing split, an `undefined` rule for
  a live register, a stub without its rules, the wrong row after each step of the unwind table, and a dropped row.
- A comparer checks functions, scopes, types, member offsets, lines, columns and marks against clang's, with a reviewed
  list of exceptions. Clang's `-dump-tokens` is the outside check for positions. It places a macro used inside another
  macro's argument at the outer one, which is the one exception.
- `llvm-dwarfdump --verify` and `readelf` report nothing. Objects link with `buster-ld`, lld and GNU ld, also with
  section garbage collection, and still read right afterwards.
- Paired 9700X runs measure `-g` in both cases, and plain compiles, which keep today's 1% gate.

Two checks run on whole corpora instead of fixtures. **One owner per register:** no two variables may claim a register
at the same address, and none may claim one that is borrowed. **Two builds agree:** at every statement, a program built
with and without `--wf-memory-locals` must show the same value for each variable that has one. A variable has one from
its initializer or first store to the end of its lifetime. Outside that, C gives it no value to compare, so a separate
check looks only at its place: hidden if it lives in a register, shown throughout its block if it lives in memory.

## What would refute it

- M0's parts add up to more than 8% in either case. The work stops there for the owner's decision.
- The debug copy changes the ordinary copy's code, addresses or time.
- The engine's own positions give many more rows than the prototype's 161 K on `sqlite3.c`. The line table is the
  largest counted row, and it grows with them.
- A reader in the table above needs more than the layout gives it.
- M5's rows cost plain compiles more than 1%.
- A batch of small units pays a fixed cost per object that `sqlite3.c` hides.

## Left out

- **MD5 checksums of source files.** Hashing `sqlite3.c` is estimated to take about as long as compiling it.
- **Entries for types that nothing uses, and for string literals.**
- **DWARF 4, DWARF64, split DWARF and compressed sections.**

New code goes in `debug.c` in `compiler/`, beside the engine's other files. Reused: #5672's way of putting several engine
copies in one executable, `wf_objcheck`'s instruction walk, `wf_bench --pair --copies`, and the deleted tape path's
DWARF writer (`c_tape_dwarf.c` at `bbd85c186ba5`) as a reference for the packer.
