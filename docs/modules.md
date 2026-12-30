# Modules

This is the design of the modules that [the structure](structure.md) is made of: which there are, what each is for, what
it may use, and who is responsible for the state that they share.
[#6269](https://github.com/buster14a/buster/issues/6269) tracks the steps that build it.

**Status.** The base is made of modules since [Mod 3b](#mod-3-the-base). For the linker and the compiler
[`src/buster/tools/ci/modules.txt`](../src/buster/tools/ci/modules.txt), the table that [the check](#the-check) reads,
describes today's files, and says of each definition that is to move where it goes. So the design is held against the
code that there is. The base and the linker reach the system through [`os.h`](hosts.md#the-system-layer) alone since
Mod 3c. [Mod 4](#mod-4-the-linker) is next, and its tool and its list of names are there.

**Numbers** are from `main` at `465eeffff` (December 25, 2026). The check ran with the pinned clang 23.1.4, and the
trial's builds are clang 23.1.8's. [The record](#evidence) has every name behind the numbers. They count the module
`preamble`, which has gone since: the units of a batch share recordings of their headers now, and those are `pp`'s
([#4961](https://github.com/buster14a/buster/issues/4961)).

## In brief

- **78 modules in eight areas.** A module may use those before it, so hardly anything goes round in circles.
- **Each name stands with its owner.** 1,074 of 9,014 definitions change their file for that. The machine code stays the
  same.
- **State has owners too:** the 623 fields of `WfEngine` belong to nine modules.
- **211 names are used against the order,** and each has a line and a reason in the table: 18 inside an area, which may
  only get fewer, and 193 where the compiler calls the optimizer or C++.
- **It was tried.** A script made these modules from today's code. Each file compiles alone, all four programs do the
  same work as today's, and built as one file they have today's machine code.

## What the owner has decided

**The design is right** (December 25): the modules, their order and names, and who owns what. Mod 2 follows when all of
Mod 1 has merged.

**Functions may change their file** (December 25). The day before the answer was no, "so the machine code stays the
same". But it stays the same either way: [the trial](#the-trial) moves them, and all four one-file builds have today's
code.

| | Uses against the order inside an area | Functions that change their file |
| --- | ---: | ---: |
| Every definition stays where it is | 244 | 0 |
| What stands in headers moves between them | 175 | 0 |
| **Functions move too** | **18** | **299 of 4,568** |

**Three conditions** hold for each step that moves definitions, Mod 3, 4 and 5. They are part of its "done":

1. **The shipped programs keep their exact machine code,** by `same-code --strict`.
2. **Each module that has code has a test of its own.** It is linked with only the modules that this one may use. The
   circles and hooks of its lines get a stand-in in the test. So the test shows that the module stands alone, which a
   build of the whole program can't.
3. **The tool that moves definitions also converts an open branch,** one that has changed a definition that moves among
   them. The tool's tests make such a change before the move and after it, and both ways have to give the same tree. A
   change that can't be carried over stops the tool, with the place.

**Circles and hooks:** a circle may only go. A hook may come, with a line and a reason of its own, but only where the
table lets hooks lead: [the rules](#uses-against-the-order).

## The rules

- **A module is one file, or several whose names begin with its name:** `convert.c` and `convert_lanes.c`. If two
  modules' names fit, the longer one counts, so `b2_verify.c` isn't `b2`'s.
- **`name.h` is all that others may include.** What a module's own files share stands in `name_internal.h`.
- **A function or a table is `static`, or its header declares it.**
- **A field, a constant or an enumerator goes with its type,** except for the fields of the structures that all share.
  These have [owners](#the-shared-state).
- **A header that only points to a structure declares its name** (`typedef struct WfHdrRecorder WfHdrRecorder;`). The
  owner defines it. So 63 of the 116 structures in today's `compiler/engine.h` leave the shared header, and 37 of them
  are private to their module.
- **What a header of the compiler calls in the optimizer or in C++ stands in a header of hooks:** `opt/capture_hooks.h`
  and `cxx/text_hooks.h`. `capture.h` and `text.h` themselves come after the compiler's headers. The compiler's `.c`
  files include the other modules' own headers. All of this stands behind the program's switch, so a program without
  that part includes none of it.
- **An inline function in a header has no static variable of its own.** clang's pragma for the one-file build can't make
  one internal, and the program wouldn't link. Ten functions have tables in them today. These go into the `.c` file, and
  the header declares them.
- **`<assert.h>` stands in `base.h` alone** (later `system.h`), and in no other file of a module. It has no include
  guard, and in some versions of glibc none around its declarations either, the 9700X's among them. Included again
  inside the pragma, it declares them anew, and clang refuses that. The container's glibc and CI's have a guard there, so
  neither finds the mistake.
- **Switches come from the build,** such as `BUSTER_WF_OPT`, since a file that compiles alone doesn't see the entry file
  that defines them today.
- **A text that is included more than once belongs to the module that includes it.** `lower_walk_expr.c` and `lower_walk_body.c`
  are `lower`'s. In `buster-opt` they also make functions of B1, and each name of B1's that they use is on the list.
- **Base modules compile for plain x86-64.** All of them do in the trial, and CI checks it from Mod 3 on. `isa.h` stands
  there for the modules with vectors, and no base module includes it. `inflate` needs AVX-512, so it stands in `linker/`
  with `zstd`: of the shipped code only the linker uses the two.

## The areas

| Area | Directory below `src/buster/` | May use |
| --- | --- | --- |
| base | itself | |
| linker | `linker/` | base |
| opt_state, the optimizer's options and state | `compiler/opt/` | base |
| cxx_state, C++'s options and state | `compiler/cxx/` | base |
| compiler | `compiler/` | base |
| optimizer | `compiler/opt/` | base, opt_state, compiler |
| cxx | `compiler/cxx/` | base, cxx_state, compiler |
| app | `app/`, and the command lines beside what they are for | all |

**The two state areas come before the compiler,** because `WfEngine` points to the optimizer's state and holds C++'s.
They still belong to the optimizer and to C++: each use by the compiler is a hook with a line.

## The modules

In their order. "Part of" means that only some definitions of that file go there, and [What moves](#what-moves) counts
them. Mod 2 gives whole files their new names, and Mod 3 to 5 cut out the parts.

### Base

| Module | Is for | Before Mod 3b | In `src/buster/` |
| --- | --- | --- | --- |
| `base` | Types and attributes that everything needs | `src/buster/base.h` | `base.h` |
| `string` | Slices of bytes, and buffers | `string.h`, part of the performance tools' `core.c` | `string.{h,c}` |
| `sha256` | Hashes | part of `core.c` | `sha256.{h,c}` |
| `json` | Reads JSON | `src/buster/json.c` | `json.{h,c}` |
| `isa` | The CPU features that a build needs, and the only way to the vector headers | `isa.h` | `isa.h` |
| `cpu` | The check at the start: which version this CPU runs | `cpu.h` | `cpu.{h,c}` |
| `os` | System calls, the clock, and the C library's late start | `os.h` | `os.{h,c}` |
| `file` | Reads a file | part of `core.c` | `file.{h,c}` |
| `arena` | Reserved and committed memory | part of `lane.c` | `arena.{h,c}`, `arena_internal.h` |
| `lane` | Threads that run one function together, their barriers and scratch arenas | `lane.c` | `lane.{h,c}`, `lane_internal.h` |
| `exit_helper` | Lets a program end before its memory is given back | part of `lane.c` | `exit_helper.{h,c}`, `exit_helper_internal.h` |

**What came out of `lane.c`** is under the MIT license, and stays in files under it. So its macros about sanitizers stand in
`arena.h` and not in `base.h`.

**Until Mod 4** `arena` and `lane` have a file more, [`NAME_state.c`](#programs-that-are-still-one-file).

**Three modules of [the layout](structure.md#layout-and-modules) can't be cut out of a file,** so they aren't in the
table yet. `system.h` comes with Mod 4b, which has the build that needs it, `process` with the test programs of Mod 4c, and
`elf.h` with Host 6. A header for time, for hashes or for CRC-32 isn't needed: compiler and linker share only tiny
functions, and the clock is in `os.h`.

### Linker

All in `src/buster/linker/`, today and then.

| Module | Is for | Today | From Mod 4b on |
| --- | --- | --- | --- |
| `inflate`, `zstd` | Decompress debug sections | `inflate.{h,c}`, `zstd.c` | `inflate.{h,c}`, `zstd.{h,c}` |
| `link` | A link's tables: names, symbols, sections, relocations | `link.c`, `link_x86.h` | `link.{h,c}`, `link_x86.h` |
| `import` | Reads objects, archives, libraries and the C library's linker scripts | `import.c` | `import.{h,c}` |
| `runtime` | Finds the C runtime's files | `runtime.c`, `runtime_paths.h` | `runtime.{h,c}` |
| `script` | A linker script's parse tree | `script.c` | `script.{h,c}` |
| `response` | Arguments from `@file` | `response.c` | `response.{h,c}` |
| `write` | Lays out, patches and writes an executable | `write.c`, `write_impl.c` | `write.{h,c}`, `write_impl.c` |
| `options` | Options about the output | `options.c` | `options.{h,c}` |
| `order` | The order of names that doesn't depend on lanes | `order.c` | `order.{h,c}` |
| `resolve` | Opens the inputs, resolves names, picks COMDAT groups, prints input paths | `resolve.c`, part of `driver.c` | `resolve.{h,c}` |
| `unwind` | Prunes unwind records | `unwind.c` | `unwind.{h,c}` |
| `converted` | The types of a converted link, for `debug` and others before `convert` | parts of `convert.c` and `convert_unwind.c` | `converted.h` |
| `debug` | Debug sections, with their strings merged | `debug.c`, `debug_strings.c` | `debug.{h,c}`, `debug_strings.c` |
| `convert` | Makes a link of the resolved inputs | `convert.c`, `convert_lanes.c`, `convert_unwind.c` | `convert.{h,c}`, `convert_lanes.c`, `convert_unwind.c` |
| `literals` | Merges strings and constants | `literals.c`, `literals_constants.c` | `literals.{h,c}`, `literals_constants.c` |
| `gc` | Drops sections that nothing reaches | `gc.c`, most of `gc_link.c` | `gc.{h,c}`, `gc_link.c` |
| `icf` | Folds identical sections between marking and compaction | `icf.c`, part of `gc_link.c` | `icf.{h,c}` |
| `place` | Where `INSERT` and an order file put sections | `place.c` | `place.{h,c}` |
| `relink` | `-r` | `relink.c` | `relink.{h,c}` |
| `driver` | A whole link, from its command line on | `driver.c` | `driver.{h,c}` |
| `wire` | What the daemon and its clients send each other | `wire.h` | `wire.h` |
| `daemon` | Keeps links in memory and patches them | `daemon.c`, `daemon_merged.c` | `daemon.{h,c}`, `daemon_merged.c` |

### The state of the optimizer and of C++

| Module | Is for | Today | Then, in `compiler/` |
| --- | --- | --- | --- |
| `opt_isa` | A target's features, a bit each | `compiler/opt/x86_64/isa.h` | `opt/x86_64/isa.h` |
| `opt_state` | The optimizer's options, and what it keeps for a unit | `compiler/opt/state.h` | `opt/state.h` |
| `cxx_token` | The kinds of a C++ token | `compiler/cxx/token.h` | `cxx/token.h` |
| `cxx_words` | C++'s keywords by dialect | `compiler/cxx/words.h` | `cxx/words.h` |
| `cxx_state` | C++'s options, and what it keeps for a unit | `compiler/cxx/state.h` | `cxx/state.h` |

### Compiler

Today's files begin with `c_wavefront_`, but for `compiler/unit.c`.

| Module | Is for | Today | Then, in `compiler/` |
| --- | --- | --- | --- |
| `number` | The arithmetic of floating constants, the same on every host | `number.{h,c}`, part of `constant.c` | `number.{h,c}` |
| `engine` | `WfEngine`, the tile, C's token kinds, failures, counters, and how the engine's memory grows | `base.h`, `compiler/memory.c` | `engine.{h,c}`, `memory.c` |
| `integer` | One operation on two integers of a size and a sign | `integer.c` | `integer.{h,c}` |
| `type` | C's types: the type word, structures, arrays, signatures, and what the target says of them | `type.c`, `target.h`, parts of `base.h`, `constant.c`, `c17_cold.c`, `lower.c` and `compiler/unit.c` | `type.{h,c}`, `type_target.h` |
| `predefs` | The predefined macros, made ready (generated) | `predefs_baked.h` | `predefs.{h,c}` |
| `numeral` | Numbers as they are written, and their pools | parts of `lex.c` and `base.h` | `numeral.{h,c}` |
| `scan` | Finds words, literals, comments and line ends in source bytes | parts of `lex.c`, `lower.c` and `base.h` | `scan.{h,c}` |
| `intern` | An identifier's number, and what it is bound to | `intern.c`, parts of `base.h` and others | `intern.{h,c}` |
| `object` | The ELF object: sections, symbols, relocations, unwind tables | parts of `encode.c` and `base.h` | `object.{h,c}` |
| `encode` | Micro-operations to machine code | `encode.c`, part of `base.h` | `encode.{h,c}` |
| `pp` | The preprocessor, and what a batch keeps of its headers | `pp.c`, `demand.c`, parts of `intern.c` and `base.h` | `pp.{h,c}`, `demand.c` |
| `lex` | Source bytes to tokens | `lex.c` | `lex.{h,c}` |
| `constant` | Constant values, what is known of them, and the operations on them | `constant.c` | `constant.{h,c}` |
| `lower` | Tokens to micro-operations | `lower.c`, `c17_cold.c`, `always_inline.c`, `decl_phrase.c`, `token_pairs.c`, `walk_expr.c`, `walk_body.c`, `lower_entity.{h,c}`, part of `base.h` | `lower.{h,c}`, `lower_c17.c`, and the others with `lower_` in front |
| `unit` | Compiles one file, stage by stage, with its tables as large as the file asks for | `compiler/unit.c`, `compiler/tables.c` | `unit.{h,c}`, `tables.c` |
| `trace` | The tracing of `buster-wf` | parts of `compiler/unit.c` and `base.h` | `trace.{h,c}`, until `buster-wf` goes |

### Optimizer

Today's files begin with `c_wavefront_opt_`, but for `compiler/opt/capture.c`.

| Module | Is for | Today | Then, in `compiler/opt/` |
| --- | --- | --- | --- |
| `ir` | The SSA form, with its printer and reader | `ir.{h,c}`, `ir_text.c` | the same |
| `mop` | B2's machine operations | `b2_layout.h`, `vec.h` | `x86_64/mop.h`, `x86_64/mop_vec.h` |
| `verify`, `interp` | Check the IR, and run it | `verify.c`, `interp.c` | `verify.{h,c}`, `interp.{h,c}` |
| `recognize` | Finds loops for T1 and T3, and reports them | `t1.c`, `t3.c` | `recognize.h`, `recognize_t1.c`, `recognize_t3.c` |
| `b2_verify`, `b2_interp` | Check what B2 made, and run it | `b2_verify.c`, `b2_interp.c` | `b2_verify.{h,c}`, `x86_64/b2_interp.{h,c}` |
| `capture` | Keeps each function's tokens and names for B1 | `compiler/opt/capture.c` | `capture.{h,c}` |
| `b1` | C to IR, and inlining | `b1_sink_hdr.h`, `b1_common.c`, `b1_vec.c`, `b1_c17.c`, `b1_sink.c`, `inline.c`, `ops.c` | `b1.{h,c}`, `b1_vec.c`, `b1_c17.c`, `b1_sink.c`, `b1_inline.c`, `b1_ops.c` |
| `b2` | IR to machine operations in registers | `b2.h`, `b2_order.c`, `b2_score.c`, `b2_edge.c`, `b2_soa.c` | the same |
| `enc` | Machine operations to bytes, 64 at a time | `enc.{h,c}` | the same, in `x86_64/` |
| `emit` | B2's operations to those that `enc` takes | `emit.{h,c}` | the same, in `x86_64/` |
| `codegen` | A captured function to code in the object | `codegen.c`, part of `compiler/opt/capture.c` | `codegen.{h,c}` |
| `opt` | The end of a unit | part of `compiler/opt/capture.c` | `opt.{h,c}` |

**`verify`, `interp`, `b2_verify` and `b2_interp` stand in front of what they judge.** So the order itself keeps a
checker from using the code that it checks ([#5834](https://github.com/buster14a/buster/issues/5834)).

### C++

| Module | Is for | Today | Then, in `compiler/cxx/` |
| --- | --- | --- | --- |
| `cxx_text` | What C's lexer and preprocessor need to read C++'s text | `compiler/cxx/text.c`, `compiler/cxx/text_macros.c`, `compiler/cxx/text_facts.h`, part of `compiler/cxx/state.h` | `text.{h,c}`, `text_macros.c`, `text_facts.h` |
| `cxx_names` | The unit's memory and its names | `compiler/cxx/names.c` | `names.{h,c}` |
| `cxx_tape` | The unit's tokens, one behind another | `compiler/cxx/tape.c` | `tape.{h,c}` |
| `cxx_index` | The index of the declarations | `compiler/cxx/index.c` | `index.{h,c}` |
| `cxx_print` | Prints both | `src/buster/compiler/cxx/print.c` | `print.{h,c}` |

### App

Today's files are in `tools/wavefront/`, the linker's two in `src/buster/compiler/`.

| Module | Is for | Today | Then |
| --- | --- | --- | --- |
| `cli` | The compilers' command line, and lists of units | `compiler/cli.c`, `compiler/cli_manifest.c` | `compiler/cli.{h,c}`, `compiler/cli_manifest.c` |
| `opt_cli` | The optimizer's options, and its record of checked functions | `compiler/opt/cli.c`, `compiler/opt/cli_record.c`, `compiler/opt/cli_objrecord.h` | `compiler/opt/cli.{h,c}`, `cli_record.c`, `cli_objrecord.h` |
| `entry` | Each program's `main` | `app/cc.c`, `app/opt.c`, `app/cxx.c`, `app/ld.c`, `app/ldc.c` | `app/cc.c`, `opt.c`, `cxx.c`, `ld.c`, `ldc.c` |

### What is on its way

**A new module gets a line at its place in the order.** Open work brings these:

| What | Place | From |
| --- | --- | --- |
| The rules about C's types | in `type`, but for those that need more of the lowering than a structure's body | [#6409](https://github.com/buster14a/buster/pull/6409) |
| The other hosts' vectors | in `isa` | [#6407](https://github.com/buster14a/buster/pull/6407) |
| C++'s and Rust's meaning of programs | an area of its own after the compiler's | [#6135](https://github.com/buster14a/buster/issues/6135) |
| `gdb_index` | after `debug` | [the linker suite](linker-suite.md#later-steps) |
| A reader of `build.ninja` with its logs, scheduler and archiver, and `service`, the only way from there to an engine | an area of its own after the linker's and the compiler's | [one-process builds](one-process-builds.md#where-the-code-goes) ([#6702](https://github.com/buster14a/buster/issues/6702)) |

The target's constants, `target.h`, go with `type`, since they name its functions. [Target 2](targets.md) gives the
target's description a place of its own.

**The table was tried on the open work.** On December 24 each of the 25 other open pull requests was merged into this
one, and the check run:

- **15 need no line.** Host 1's is among them, with 2,662 new lines in `isa.h`.
- **Seven need one to three lines,** for a new file, for a new function in a file that several modules share, or for a
  hook.
- **#6398 and #6409** need more. #6357, which deletes `enc_wide`, conflicts with `main` itself and wasn't tried.

**All nine but #6409 have merged since,** and four that opened later: #6424, the types' first slice about constants;
#6417, with 1,200 new lines in the lexer and the preprocessor; #6425 about code that can't run; and #6440 about the C++
library's place. Their lines are in the table: three modules more (`number`, `integer`, `constant`), a place for new
files and names, three hooks, and one circle. The size of a pointer's target can need a structure whose body nobody has
read yet, and `lower` has the reader. #6391 brought `wire`.

Mod 2 moves the first file only when the check passes on the `main` of that day.

## The shared state

`WfEngine` stays one structure in `engine.h`, since its layout is tuned. **A table belongs to the module that makes it
grow, a value to the module that it is about.** The `owner` lines name each group of fields. This counts the fields that
some module uses:

| Owner | Fields | What they are | Modules that write them besides, with how many | Modules that only read some |
| --- | ---: | --- | --- | --- |
| `engine` | 127 | The source text, the tile, the failure, the command line, counters, and what is kept for the preamble pool | unit 80, lower 33, preamble 33, pp 24, cli 22, entry 10, b1 7, intern 6, lex 6, encode 5, cxx_text 5, type 3, object 3, trace 3, codegen 3, capture 2, opt 2, cxx_tape 2, numeral 1, cxx_names 1, cxx_index 1 | scan, cxx_print, opt_cli |
| `type` | 30 | Tables of structures, members, arrays and signatures, and the numbers of long type extras | unit 23, lower 21, preamble 20 | constant, trace, capture, b1 |
| `numeral` | 13 | The pools of integers and floating values | unit 12, intern 10, pp 10, preamble 10, scan 5 | constant, lower, trace, capture, b1, cxx_print |
| `intern` | 53 | The tables that find a name, and by its number its spelling, binding, tag, visibility and assembler name | unit 51, preamble 21, lower 14, pp 13, capture 4, b1 1 | object, trace, codegen, opt, cxx_tape, cxx_index, cxx_print |
| `object` | 73 | Section contents, symbols, relocations, aliases and start functions | unit 59, lower 43, preamble 33, codegen 18, encode 13, b1 9, lex 1, entry 1 | capture, opt, cli |
| `encode` | 12 | Micro-operations, labels and jumps to patch | unit 9, lower 7, preamble 6, codegen 1 | trace, capture |
| `pp` | 143 | Macros, conditions, included files, and what is replayed of a header | unit 116, preamble 57, lex 7, cxx_text 6 | lower, cxx_tape, cli |
| `lex` | 12 | Raw literals, and where a skipped group stands | unit 9, preamble 4, entry 1 | lower |
| `lower` | 160 | Expressions, statements, the function at hand, initializers, and bodies that wait | unit 81, preamble 66, b1 28, capture 12, codegen 2, opt 1 |  |

- **`unit` writes 440 of them,** because it sets them up and clears them for the next file. **`preamble`** saves and
  restores many.
- **"Writes" includes handing out an address or a pointer** through which the receiver can write.
  `modules state WfEngine` prints writers and readers of each field.
- **What `WfEngine` holds by value** stands in `engine.h` in front of it. Its fields belong to their owners all the same.

The other shared structures:

| Structure | Owner |
| --- | --- |
| `WfOptCtx`, `WfOptUnitStore`, `WfOptFnDesc` | `capture`. But `b1_sink` and `tok_tail_dirty` are `b1`'s, `checking` is `codegen`'s, and `cfg` is `opt_state`'s |
| `WfOptCfg` | `opt_state`: the command line sets it, everybody reads it |
| `CxxUnit` | `cxx_text` 7, `cxx_index` 6, `cxx_names` 5, `cxx_tape` 4, and the options, which are `cxx_state`'s |
| `ForeignLink` | `converted`. `convert` fills it, `gc` makes a smaller one, and `debug`, `literals`, `place`, `driver` and `daemon` change parts |

## Uses against the order

**A circle** is inside an area. The list may only get shorter, and none may spread to another program.

**A hook** leads from one area to another. The table's line `hooks` says where that may be:

- **Only the compiler has hooks,** into the optimizer, C++ and the state of both.
- **The base can never have one,** and no other area has any today.
- **A new hook needs a reason that is new.** The check lists it, so a review sees it. To put it under a reason that is
  there already is refused.
- **A new direction between areas that exist is refused.** That changes the design, so it is the owner's decision. A new
  area, such as Rust's, comes with its own.

**The 18 circles** and why they are there:

| User | Uses | Reason | When it goes |
| --- | --- | --- | --- |
| `resolve` | `daemon_cache_map` of `daemon` | A daemon keeps the inputs of earlier links mapped, and the reader asks it for one | `resolve` could be handed the function instead |
| `type` | `wf_ensure_struct_parsed` of `lower` | A structure's body is read when somebody first needs its size, and `lower` has the reader | `type` could be handed the reader |
| `intern` | `wf_id_needs_dyn_line` of `pp` | The tables of words keep whether a word is `__LINE__` or a macro with it | |
| `object` | `wf_flush_and_patch_tile` of `encode` | The last code has to be out before the object is written | |
| `capture` | `wf_opt_forget_function_cold` of `codegen` | `codegen` keeps what a call needs to know of a function, which goes when its name gets another meaning | |
| `engine`, `encode`, `lower`, `unit` | 13 of `trace`'s functions, in `buster-wf` alone | It records what the engine does, in the place where it happens | With that program |

**The 193 hooks** by reason:

| Reason | From | To | Hooks |
| --- | --- | --- | ---: |
| The engine holds the unit's state of the optimizer and of C++ | `engine` | `opt_state`, `cxx_state` | 2 |
| The optimizer's options also decide what the preprocessor defines, how `-O0`'s code uses the CPU, and once which units could share a preamble | `pp`, `lower`, `unit`, `preamble` | `opt_isa`, `opt_state` | 17 |
| The optimizer begins and ends with the unit | `unit` | `capture`, `opt` | 5 |
| The optimizer defines macros of its own, and a `#pragma STDC` goes into the captured tokens | `pp` | `capture` | 2 |
| The optimizer reads a function after what follows it, and a structure whose body comes there isn't complete in it | `type` | `capture` | 1 |
| A name can get another meaning after a function that uses it has been captured | `intern`, `lower` | `capture` | 6 |
| `lower` captures each function's tokens, names and types as it reads them | `lower` | `opt_state`, `capture` | 47 |
| The walk over expressions and statements is one text, and in `buster-opt` it also makes B1's functions | `lower` | `b1` | 55 |
| The walk has a binary operator with both of its operands, and in `buster-opt` B1 makes the operation | `lower` | `b1` | 2 |
| `-O0`'s lowering also runs for its checks alone, and B1 knows builtins that it doesn't | `lower` | `codegen` | 1 |
| A call that doesn't return ends B1's block, and only the walk knows where its statement ends | `lower` | `b1` | 1 |
| Code that can't run still names functions that are held back, whose errors count | `lower` | `codegen` | 1 |
| C's and C++'s tokens are numbered in one list | `engine`, `pp` | `cxx_token` | 3 |
| C++ has suffixes of literals, a prefix and a digraph that C doesn't have | `scan`, `pp`, `lex` | `cxx_token`, `cxx_text` | 6 |
| C++'s keywords have the first numbers of all names, and long names have a table of their own | `intern`, `unit` | `cxx_words`, `cxx_text` | 6 |
| The tape takes a tile's tokens in runs, each with its place in the text | `intern`, `pp`, `lex` | `cxx_state`, `cxx_text` | 14 |
| Raw strings and digit separators are rewritten in the text, before C's stages read it | `pp`, `unit` | `cxx_text` | 5 |
| C++'s conditions have words, numbers and queries of their own, and its macros and directories are clang's and libstdc++'s | `pp`, `unit` | `cxx_state`, `cxx_text` | 17 |
| C++ keeps the tokens of the whole unit, which it takes tile by tile | `unit` | `cxx_tape` | 2 |

**By user and owner:**

| User | The optimizer's state | The optimizer | C++'s state | C++ |
| --- | --- | --- | --- | --- |
| `engine` | opt_state 1 | | cxx_token 1, cxx_state 1 | |
| `scan` | | | cxx_token 1 | cxx_text 2 |
| `type` | | capture 1 | | |
| `intern` | | capture 3 | cxx_words 1, cxx_state 1 | cxx_text 6 |
| `pp` | opt_state 2 | capture 2 | cxx_token 2, cxx_state 5 | cxx_text 21 |
| `lex` | | | cxx_state 2 | cxx_text 5 |
| `lower` | opt_isa 2, opt_state 12 | capture 40, b1 58, codegen 2 | | |
| `unit` | opt_state 6 | capture 3, opt 2 | | cxx_text 4, cxx_tape 2 |
| `preamble` | opt_state 5 | | | |

## Mod 3: the base

The owner's decision of December 28. Three pull requests, in this order, so that the move and the change of `buster-ld`
are judged apart:

| | Brings | Judged by |
| --- | --- | --- |
| **3a** | The tool that moves definitions, with the list of names in it, not in force yet | Its tests, `lane.c`'s history, and a trial of 3b's move |
| **3b** | The modules, their tests, and CI's checks | The same *code* in all five programs, and [the account of the definitions](#every-definition-is-accounted-for) |
| **3c** | The base and the linker [on `os.h`](hosts.md#the-system-layer) | A full comparison of the linker, and the same *code* in the other four programs |

**In 3b and 3c, a program with a hot function that has moved is timed,** also when its *code* is the same: `buster-cc` on
the eight corpora at `-O0`, `buster-opt` on them at `-O2`, `buster-cxx` on its `headers`, and `buster-ld` and
`buster-ldc` by the linker's comparison. Each has to stay within 1%, or the limits of [that comparison](commands/linker-comparison.md#reading-the-report). Build times are compared in both.

**Mod 3 needs no hold and no receipt,** unlike Mod 2, 4, 5 and 8, because it touches few files. But others go on changing
them, such as `os.h` in [#6625](https://github.com/buster14a/buster/pull/6625). So the proofs of a trial don't count for the
merge. 3b takes the files apart again on the `main` that it merges into, accounts for the definitions there, and tries the
merge of every open branch that changes one of these files.

### Programs that are still one file

Until Mod 4 brings the build table, `base_unity.c` puts the base into each program that is one file, by
[the recipe of the one-file build](structure.md#build). It stands beside the modules, and Mod 4 deletes it.

**`build/compiler` is four units that share state.** The modules don't know of it, and have no line with `BUSTER_UNIT`:

- **One unit defines the shared variables, and the other three declare them.** They stand in `os.c`, `arena_state.c` and
  `lane_state.c`, which `base_unity.c` includes in the unit of `main` alone, and in every program that is one file. A
  weak definition in each unit wouldn't do: thread-local data would take its space once per unit.
- **There are 19 of them,** and 21 in sanitizer builds, with the two switches that let a test limit threads and memory.
  `arena` and `lane` have one each, since `arena` may not use `lane`.
- **The two of `os.c` are the benchmarks' too.** The C library starts once in a process,
  while a benchmark has an arena and lanes of its own.
- **The three variables of `exit_helper` are each unit's own.**
- **The report of the threads,** which runs at the end of the process, stands in the unit of `main`.
- **Mod 4 puts the variables back** into the `.c` files.

`same-code` doesn't see this program. So 3b compared its thread-local data, its start page, and the functions that run at
its start and end. `compiler test-lanes` stays until Mod 4. It also has the tests of this program (`src/tests/app/main.c`):
the start page, which needs `arena`, `exit_helper` and the link script together, and the shared state. Every unit has to
find each variable at the same address and read what the unit before it wrote, and a second thread finds thread-local
state of its own.

### How definitions move

[`restructure`](commands/restructure.md) moves them, from a committed list beside its map, `restructure.names`. It needs no
libclang, so every session can bring its branch over.

- **The list** says which names go to which file. In a header a function or a variable is only declared, and its
  definition goes to the module's `.c`. It also has the top of each new file, what an `#include` of an old file becomes,
  and which macro has which value (`BUSTER_UNIT`).
- **`apply` cuts a file** into definitions by its text, and takes `static` off what a header declares. A comment goes with
  what stands behind it, and an `#if` with everything inside it. What the tool can't name stops it, with the place.
- **A list is staged first,** and begins with the line `staged`, as that of the linker does since 4a. `check` and `merge` pass
  over it then, and only `apply --staged` uses it. The commit that moves the definitions takes that line away, and the tool
  alone makes it.
- **`merge` moves the commit that a branch started from and the branch itself,** and lets Git merge these with `main`. So
  a change inside a definition goes along with it. It applies the moves that are in force in `main` and weren't yet where
  the branch started: none, one, or both for a branch from before Mod 2. A second run changes nothing.
- **Nothing gets lost quietly.** Some text has no place after the move, such as an `#if` about `BUSTER_UNIT`, or the
  `static` of what a header now declares. If a branch has changed that, the tool stops before it writes anything, and
  names the line.
- **A new definition of a branch** goes where its name fits. Otherwise it stays in the file with the old name, and the tool
  names it. `core.c` is gone since 3b, so there the tool stops, with file and line, until the definition gets a place
  (`--place NAME=FILE`).
- **`check` finds** a definition in a file that it has left.

Mod 4 and 5 use the same tool, each with a list of its own. There a script writes the list, from the uses that `modules raw`
knows ([how](#where-each-definition-goes)).

### Every definition is accounted for

`same-code` sees five programs. A function that they don't use, or one that only sanitizer builds have, could get lost
without a trace. So there is a second proof ([how to run it](commands/restructure.md#try-a-move)):

- **`modules raw` says what each item contributes.** A function has a body or is a prototype. A variable is declared `extern`, or defined tentatively, or initialized. A type
  has its body or only its name. Macros and assertions are kinds of their own.
- **`restructure account` compares these lists** of the tree before and after the move. It only reads them. In each build,
  every definition has to be there again exactly once: of the same kind, in the file that the list of names gives, and
  with the same text, byte for byte. What the move itself takes off is taken off the old text first, by the tool's own
  routine, and nothing else may differ: no blank in a string, no indentation, no `static` of a local variable.
  Declarations don't count as definitions.
- **A variable that units share has exactly one owner among them,** by its name and for each kind of build.
- **The tool's own cut has to agree with clang,** piece by piece, on the name and on what it contributes. Two definitions
  of one name count apart, such as the two of `wf_sys_call6`. A piece that clang never sees needs a line with the reason.
  For the base that is one, a branch of `os.h` for GCC. What is changed by hand gets such a line too.
- **An assertion has no name.** It is known by its text, and has to be in each build that had it, in any file.
- **`build/compiler`'s four units become many in Mod 4.** So what its units have counts together there, and once.

**The builds** are those of `modules.txt` and of `modules-builds.txt` beside it: `buster-ld` and `buster-cc` under each
sanitizer, the engine as the static analyzer sees it, `build/compiler`'s units, plain and with ASan, and a benchmark.

### Their tests

- **`src/tests/test.{h,c}`** are the framework, in its simplest form: `BUSTER_TEST(name)` registers a test and
  `BUSTER_CHECK(condition)` counts and reports. The program takes names, `--list`, `--seed` and `--rounds`. A test without
  a check fails, and so does a name that fits nothing.
- **A crash costs one test.** The tests run in a process of their own. One that ends it, by a signal or by `exit(0)` alike,
  has failed, and those behind it run in a new process. For a debugger, `--here` runs them in the program itself.
- **`module-tests`,** a tool beside `modules`, reads `modules.txt`, compiles each module alone, links its test with only
  what it may use, and runs it. The table's lines `test` name each module's test, and `alone` the sets of flags. If one
  module of an area has a test, all with code need one.
- **They run on a CPU that can run them.** The static analyzer's job may get a runner without AVX-512, so it builds them
  for plain x86-64. The correctness rows build them for their own target and sanitizer, on runners that are checked for
  AVX-512. Both build each module with the linker's flags and with the compiler's.
- **`os.h` has two forms,** and its test runs in both in ordinary builds. Under a sanitizer it runs in the one that `os.h`
  picks there, and checks that this is the right one.
- **`isa.h`** refuses plain x86-64 on purpose. It keeps its own test, `wf_host_isa_test`, whose audit of the sources also
  reads the files of the base that the compiler uses.

```sh
clang -O2 -o build/module-tests src/buster/tools/ci/module-tests.c
mkdir -p build/modules-out
build/module-tests build/modules-out -- -march=x86-64                   # all of them, about 6 s
build/module-tests build/modules-out arena os -- -march=native -fsanitize=address,undefined
```

### The last part: `buster-ld` on `os.h`

3c changed `buster-ld`'s code, so other proofs took the place of `same-code` there:

- **What it links stays the same.** `wf_bench --linker outputs` links the ten inputs of the full comparison directly,
  through the daemon, and by the client's fallback, and compares the files with the parent's.
- **Each of the 15 edits** through the daemon is patched or linked in full as before, there and back.
- **All 35 rows** of the comparison are within their limits.
- **The other four programs keep their *code*,** although the engine includes `os.h`.

### Tried before it was decided

**The tool of 3a** has made the whole move in a trial, on `87f7c0909`
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/definitions-move-tool-6269-2026-12-28)).
The changes by hand that clang needs were a script's.

| | |
| --- | --- |
| Definitions, over 26 builds | 5,514, each there again once, where the list says, with its text byte for byte. 17 and 19 shared variables, each with one owner |
| The 26 open pull requests of that hour | 23 give the same files whether they come over the move, or merge first and are moved then. The other three have conflicts with `main` itself |
| The 113 commits that had changed `lane.c`, moved before and after | No changed line is lost. In 48 of them something changes that has no place after the move, and there `merge` stops |

**Before that,** a script did the move of `lane.c` alone, and clang judged the result ([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/base-modules-trial-6269-2026-12-28)):

| | |
| --- | --- |
| `buster-ld` with `arena`, `lane` and `exit_helper` | The same assembly as today, line for line |
| `build/compiler`, linked from its units | The same sizes of thread-local data, of the start page, and of the lists of start and end functions. `test-lanes` passes |
| The account of `lane.c`'s definitions, in 13 builds | 4,083 before and after, each in its place, and all but one with the same text. That one is `thread_context`, whose first line an `#if` about `BUSTER_UNIT` chooses. 17 shared variables in ordinary builds and 18 with ASan, each with one owner |
| Planted faults, with name, file and line left in place | A body that became a prototype, a variable that became `extern`, and a statement missing in a function of sanitizer builds are all found. `modules raw` of today shows none of them |
| The six files that 3b takes apart, cut by text, in 21 builds | 531 definitions and 123 declarations, each in exactly one piece. The text alone says of 613 of 614 pieces what clang says. The last one is `thread_context` |

## Mod 4: the linker

The owner's decision of December 28. Three pull requests, in this order:

| | Brings | Needs |
| --- | --- | --- |
| **4a** | What `restructure` has to learn, the linker's list of names, not in force yet, and what the next two are judged with | Mod 3 |
| **4b** | The linker's modules, and [the build](structure.md#build) for them. `build/compiler` stays, with all its commands | 4a, and hours without a merge |
| **4c** | The test programs, and a test for each module. `link-foreign` goes | 4b, and hours without a merge |

**All evidence for 4b is for one base and one tree:** the account of the definitions, the same *code* in all five programs,
the linked files, every test, and the build times. [A receipt](commands/receipt.md) names both, and the queue holds the
candidate against it. If `main` moves first, the tool moves the definitions again, and everything is shown again.

### Where each definition goes

**Each module gets `name.h` and `name.c`,** and `name_internal.h` where its own files, its tests or a benchmark need more. No
function changes, and 12 definitions change their module: the lines `moves` of the table.

- **A script writes the list** from what clang says of the code on that day, so nobody has to choose for 4,300 definitions.
  What another module uses stands in `name.h`, what only a file of the same module or a test uses in `name_internal.h`, and
  the rest is declared nowhere. What a declaration needs itself goes with it, but for a structure of a later module that it
  only points to: there it names the structure.
- **Each file includes what it uses,** of ours and of the system's. That is checked with the headers of three versions of
  glibc: CI's, the 9700X's, and the one of Ubuntu 24.04.
- **The list is made anew right before 4b's move,** because other pull requests go on changing the linker. The one that 4a
  has shows that it works, and what a review of it can look at.
- **Three tools of `build/compiler`** come along with their tests: `call_graph`, `profile` and `parallel`. Their tests use dozens of
  their private functions, so otherwise they would have to stay in one unit.
- **By hand** come the entry files, the benchmarks, the files in `src/buster/unity/`, and `arena` and `lane`, which get their
  state back.

**Tried on 4a's tree** (December 30,
[the scripts and the results](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-names-6269-2026-12-30)):

| | |
| --- | --- |
| Moved | 5,200 pieces of 75 files, into 160 files |
| The new files | 28 of code, 21 headers and 14 internal ones for the linker. 41 of code, each with a header, for its tests, and 12 for the three tools |
| Definitions, in `build/compiler` and `buster-ld` | 7,352, each there again once, where the list says, with its text byte for byte |
| Variables that `build/compiler`'s units share | 37, each with one owner |
| Each file alone | All 165 compile, with `-Wmissing-prototypes`, `-Wmissing-variable-declarations`, and each of the three glibcs |

**The first trial,** of December 28, also built the programs
([record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/linker-modules-trial-6269-2026-12-28)).
`buster-ld` as one file had today's code, 438 functions and 1,010 other pieces. All suites of the linker and the base passed,
but for 11 checks that need what the trial had left out, such as the program that counts threads. An edit of `import.c` built
in 0.8 s on the 9700X instead of 3.8 s.

### Its tests

- **Every test registers itself,** as the base's do. `test-base` and `test-linker` run them. `build/compiler test-foreign` and
  the other commands stay until Mod 7, because CI, the packages and the 9700X's jobs call them. They run the same tests in
  groups.
- **Tests start the `buster-ld` that ships.** Until 4c they start a copy of the linker inside `build/compiler`, with other
  settings and without the daemon.
- **What counts or refuses threads** starts `build/test-buster-ld`: the objects of that build's `buster-ld` and one of the
  tests, linked with `--wrap=pthread_create`. It counts the starts, refuses them if a test asks for that, and says how many
  were asked for, refused and made. If none can start, the link runs on one lane and has to end well.
- **`process` becomes a module of the base.** It starts a program with its output in files, a time limit, and an environment
  without Buster's variables. An inherited `BUSTER_LD_SOCKET` would send a test's links to somebody's daemon.
- **13 of the 21 modules with code have a test today** that can be linked with only what the module may use. `script`,
  `response`, `options`, `order`, `literals`, `place`, `relink` and `daemon` get a small new one.
- **What the units' test says about threads stays:** which variables each thread has for itself, that all others are shared,
  and what a new thread starts with.

## What moves

1,074 of 9,014 definitions with a name: 299 functions, 250 inline functions, 361 macros, 122 types and 42 tables. The
rest keep their file, under its new name. The base's have moved with Mod 3b, and these are left:

| From | To |
| --- | --- |
| `compiler/engine.h` | `type` 145, `pp` 126, `lower` 97, `intern` 52, `object` 23, `encode` 16, `preamble` 14, `trace` 11, `unit` 10, `numeral` 7, `scan` 7, `lex` 1 |
| `compiler/lex.c` | `scan` 66, `numeral` 28, `pp` 7, `intern` 1 |
| `compiler/unit.c` | `preamble` 41, `trace` 28, `pp` 6, `type` 4, `object` 3, `lower` 3, `intern` 2, `engine` 1, `encode` 1 |
| `compiler/encode.c` | `object` 86 |
| `compiler/intern.c` | `pp` 25, `unit` 1 |
| `compiler/cxx/state.h` | `cxx_text` 16 |
| `compiler/constant.c` | `type` 9, `number` 5 |
| `compiler/opt/capture.c` | `codegen` 8, `opt` 6 |
| `compiler/lower_always_inline.c` | `engine` 11 |
| `compiler/lower.c` | `scan` 9, `type` 1 |
| `linker/convert.c` | `converted` 7 |
| `compiler/lower_c17.c` | `type` 2 |
| `linker/order.c` | `resolve` 1 |
| `linker/convert_unwind.c` | `converted` 1 |
| `compiler/pp.c` | `engine` 1 |

With the new file from [#6479](https://github.com/buster14a/buster/pull/6479) the table now has 79 modules, including `icf`.
The table gives it `foreign_gc_link_compact` and its wrapper `foreign_gc_link`. They coordinate marking,
folding and compaction, so `icf` can use `gc` in that order. Both the folding report and the link map
print input paths. Their shared `foreign_driver_map_object` belongs to `resolve`, which knows each input
and its archive member.

## The check

`src/buster/tools/ci/modules.c` parses each program with clang's C library, so it sees what clang sees:

- **The syntax tree** has every use of a function, type, field, enumerator, table and variable, whichever header made it
  visible.
- **The preprocessor's record** has the macros that are expanded, but neither those inside another macro's text nor one
  that is handed to another by its name. So the tool reads these texts too. Each macro that a text names counts, whether
  anybody expands it or not.
- **A macro's name can have several definitions.** What a text names is the last one before the text, and any later one.
  If the text's own module defines the name too, it is a parameter by convention, as the macro of a list's rows is. Then
  a later one counts for the place that expands the text under it.
- **A name that is made with `##`** counts for the file that expands it. If it is a macro, nothing reports it. Then
  every macro that fits the text's fixed part counts as used.

**The user of a name is who wrote it.** What a macro or an inline function uses counts for the module that defines it,
not for one that expands or calls it. An assertion counts for the definition before it, or for a macro between the two
that it names.

**It fails** on a use against the order that has no line, on a line that nothing needs any more, on a file that no line
has, and on one that no program has. A line without a reason isn't read, and neither is a hook where none may lead.

**In an area whose modules have tests** it also looks at the `#include` lines. A file includes headers of its own module and
of those that this one may use, but no `NAME_internal.h` of another one, no code, and nothing that is no module's.

**With the parent's table it also fails** on a circle that is new or in one more program, on such a hook without a new
reason, on a hook that has become a circle, on the reverse without a new reason, and on a new direction between areas
that were there. Programs count by their names. One that the parent's table lacks may have the circles and hooks of
those that its line `like` names, and without such a line none.

**It refuses to check nothing:** a program, an option or a structure that there isn't, a table without programs, and a
proof that found nothing to try for some kind of name.

```sh
llvm=PATH                         # with include/clang-c and lib/libclang.so
clang -std=c17 -O2 -Wall -Wextra -Werror -I$llvm/include src/buster/tools/ci/modules.c -o build/modules -L$llvm/lib -lclang -Wl,-rpath,$llvm/lib
build/modules check               # about 3 s
build/modules check --before /tmp/parents-modules.txt
build/modules check --area base --builds src/buster/tools/ci/modules-builds.txt   # as CI does: one area, in the sanitizer builds too
build/modules offers buster-cc # what each module offers, by name, with its users and programs
build/modules state WfEngine      # each field with its owner, writers and readers
build/modules circles             # the circles and hooks behind their reasons, last those that lack a line
build/modules raw buster-ld       # each definition and declaration with what it gives, and each use, for a script
build/modules --self-test src/tests/tools/ci/modules
```

**What it leaves out:** tests, and what stands in for the C library at the start (`app/cc_start.c`). The table's
`outside` lines name them.

**What it can't see:**

- **A structure that is used without its name,** as in `sizeof(*p)`. The compiler then asks for the definition.
- **A pointer to a later structure** isn't a use inside an area, since a name is all that it needs. A pointer to an
  array of it is one, and between areas any pointer is.
- **A write through a pointer** that a function has kept. The place where it got the pointer counts as a write.

**It also refuses [ways past `os.h`](hosts.md#past-osh).** The table's line `way` names the module that alone may reach
the system, and the areas where that counts, `calls` the C library's functions that reach it, and `past` the exceptions
with a reason each. A call counts by the name of a function that the program has no body of, whoever declares it, and so
does a `syscall` instruction. An exception that nothing needs any more is a problem too.

**CI runs it** for the base, in the static analyzer's job, also over the sanitizer builds, where `arena` uses more. The
other areas follow with Mod 4 and 5. But who may reach the system is `os`'s rule, so there it covers the linker already.
The library is 43 MB compressed and 207 MB on disk. It comes with
[the reduced toolchain](hosted-toolchain.md#reduced-inputs-5967), and only this job unpacks it
(`BUSTER_HOSTED_LIBCLANG=1`).

## How it was proven

### The trial

A script made the modules from today's code by the table: headers, internal headers, headers of hooks, and the `.c`
files.

| Program | Files | Each compiles alone | Tests with the program made of modules | As one file: today's machine code |
| --- | ---: | --- | --- | --- |
| `buster-cc` | 55 | yes | 816 units give the same object, and 258 are refused by both, with the same messages. None differs | yes, 1,441 functions and 1,497 other pieces |
| `buster-opt` | 70 | yes | the same, at `-O2` and at `-O0` | yes, 2,133 functions and 2,205 other pieces |
| `buster-cxx` | 55 | yes | `wf_cxx_check`: its four groups have 0 failures | yes, 1,346 functions and 2,925 other pieces |
| `buster-ld` | 33 | yes | the suites of its clients and its daemon: 2,094 checks, 0 failures | yes, 432 functions and 977 other pieces |
| `buster-wf` | 54 | yes | not run: a test program itself, which includes the engine | not compared |

The 1,074 units are SQLite, its shell, Lua, c-testsuite, `src/samples/compiler`, 400 files of musl and the main files of
RAD's programs. Most of what is refused are samples in `src/samples/compiler` that have to be.

**It also corrected [the recipe of the one-file build](structure.md#build).** Clang's pragma mustn't cover variables
inside functions, or the program doesn't link. The document has the new form.

### The check itself

| | Result |
| --- | --- |
| Forbidden uses, two of each kind for each module in each program | 1,807 planted, all found. No permitted one of 2,208 was refused |
| One use swapped for another, so that no count changes | 16, all found |
| The oracle: a name is changed where it is defined, and clang's errors have to be at the uses | 966 names of all kinds in ten programs, no difference unexplained |
| `--self-test` | 321 cases, among them names made with `##`, nested macros, `offsetof`, a hook in each forbidden direction, one without a reason, a new one under an old reason, a circle that spreads to another program, and commands that would check nothing. Two walks with a planted fault, which both proofs have to notice |
| Faults planted in the tool itself | 166. The self-test finds all but one, which changes nothing |

### Open

- **The step's own pull requests** prove the same again, on the code of their day, and run the whole inventory.
- **The first trial timed nothing,** neither speed nor builds. The machine code was the same, and so was its order in the
  file. [Mod 3b and 3c](#mod-3-the-base) do time: every program with a hot function that has moved, and the builds.
- **The first trial's script** is no tool of this repository. [`restructure`](commands/restructure.md) is, and it
  [converts branches](#how-definitions-move) too.
- **The linker's and the compiler's modules have no tests of their own yet.** In the trial each compiles alone, but it is only
  linked with all others. The base's have them since Mod 3b, and the linker's come with [Mod 4c](#its-tests).

## Evidence

[The record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/module-design-6269-2026-12-24)
has the complete lists by name for all programs and for each (what every module offers, its users, the state with its
writers and readers), the lists of both other variants, the scripts of the trial, and the results.
