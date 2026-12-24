# Modules

This is the design of the modules that [the structure](structure.md) is made of: which there are, what each is for, what
it may use, and who is responsible for the state that they share.
[#6269](https://github.com/buster14a/buster/issues/6269) tracks the steps that build it.

**Status.** Only [the check](#the-check) and its table, [`tools/ci/modules.txt`](../tools/ci/modules.txt), are built.
The table describes today's files, and says of each definition that is to move where it goes. So the design is held
against the code that there is.

**Numbers** are from `main` at `6453e1db8` (December 24, 2026). The check ran with the pinned clang 23.1.4, and the
trial's builds are clang 23.1.8's. [The record](#evidence) has every name behind the numbers.

## In brief

- **74 modules in eight areas.** A module may use those before it, so hardly anything goes round in circles.
- **Each name stands with its owner.** 1,026 of 8,523 definitions change their file for that. The machine code stays the
  same.
- **State has owners too:** the 602 fields of `WfEngine` belong to nine modules.
- **205 names are used against the order,** and each has a line in the table: 17 inside an area, which may only get
  fewer, and 188 where the compiler calls the optimizer or C++.
- **It was tried.** A script made these modules from today's code. Each file compiles alone, the programs pass a quick
  test, and built as one file they have today's machine code.

## For the owner to decide

**May functions change their file?** On December 24 the answer was no, "so the machine code stays the same". But it
stays the same either way: [the trial](#the-trial) moves them, and all four one-file builds have today's code. So the
question is open again:

| | Uses against the order inside an area | Functions that change their file |
| --- | ---: | ---: |
| Every definition stays where it is | 223 | 0 |
| What stands in headers moves between them, as decided | 157 | 0 |
| **Functions move too: recommended, and what this document describes** | **17** | **285 of 4,302** |

- **For it:** lexer, interner, preprocessor and lowering then stand in one order. Each can be read, tested and changed
  with only what comes before it.
- **Against it:** an open branch that changes one of these functions doesn't merge by itself in the step that moves it.
  The tool that moves files learns to move definitions, and such a branch runs it on itself, as for Mod 2.
- **If the answer stays no,** the `moves` lines of `.c` files leave the table, and the list gets 157 lines. `type`,
  `numeral`, `scan` and `object` are then headers without a `.c` file, and what is cut out of a `.c` file stays there:
  `preamble`, `trace`, `opt`, `arena`, `exit_helper`, `converted`, `sha256` and `file`.

**One rule is mine:** the list of circles may only get shorter, as decided. A new use *between* areas, a hook, is
allowed if it gets a line, because C++ and the reader that `-O0` and the optimizer share
([#6089](https://github.com/buster14a/buster/issues/6089)) will need more of them.

## The rules

- **A module is one file, or several whose names begin with its name:** `convert.c` and `convert_lanes.c`. If two
  modules' names fit, the longer one counts, so `b2_verify.c` isn't `b2`'s.
- **`name.h` is all that others may include.** What a module's own files share stands in `name_internal.h`.
- **A function or a table is `static`, or its header declares it.**
- **A field, a constant or an enumerator goes with its type,** except for the fields of the structures that all share.
  These have [owners](#the-shared-state).
- **A header that only points to a structure declares its name** (`typedef struct WfHdrRecorder WfHdrRecorder;`). The
  owner defines it. So 62 of the 111 structures in today's `c_wavefront_base.h` leave the shared header, and 37 of them
  are private to their module.
- **What a header of the compiler calls in the optimizer or in C++ stands in a header of hooks:** `opt/capture_hooks.h`
  and `cxx/text_hooks.h`. `capture.h` and `text.h` themselves come after the compiler's headers. The compiler's `.c`
  files include the other modules' own headers. All of this stands behind the program's switch, so a program without
  that part includes none of it.
- **An inline function in a header has no static variable of its own.** clang's pragma for the one-file build can't make
  one internal, and the program wouldn't link. Ten functions have tables in them today. These go into the `.c` file, and
  the header declares them.
- **Switches come from the build,** such as `BUSTER_WF_OPT`, since a file that compiles alone doesn't see the entry file
  that defines them today.
- **A text that is included twice belongs to the module that includes it.** `lower_walk_expr.c` and `lower_walk_body.c`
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

| Module | Is for | Today | Then, in `src/buster/` |
| --- | --- | --- | --- |
| `base` | Types and attributes that everything needs | `src/buster/base.h`, part of `lane.c` | `base.h` |
| `string` | Slices of bytes, and buffers | `string8.h`, part of `tools/performance/core.c` | `string.{h,c}` |
| `sha256`, `file` | Hashes, and reading a file | part of `core.c` | `sha256.{h,c}`, `file.{h,c}` |
| `json` | Reads JSON | `tools/performance/json.c` | `json.{h,c}` |
| `isa` | The CPU features that a build needs, and the only way to the vector headers | `host_isa.h` | `isa.h` |
| `cpu` | The check at the start: which version this CPU runs | `host_tier.h` | `cpu.h` |
| `os` | System calls, and the C library's late start | `c_wavefront_sys.h` | `os.{h,c}` |
| `arena` | Reserved and committed memory | part of `lane.c` | `arena.{h,c}` |
| `lane` | Threads that run one function together, their barriers and scratch arenas | `lane.c` | `lane.{h,c}` |
| `exit_helper` | Lets a program end before its memory is given back | part of `lane.c` | `exit_helper.{h,c}` |

`process`, `time.h`, `hash.h`, `crc32.h`, `elf.h` and `system.h` of [the layout](structure.md#layout-and-modules) can't
be cut out of a file, so they aren't in the table yet. Mod 3 writes those that two areas need.

### Linker

Today's files are in `src/buster/compiler/`.

| Module | Is for | Today | Then, in `linker/` |
| --- | --- | --- | --- |
| `inflate`, `zstd` | Decompress debug sections | `inflate.{h,c}`, `zstd_decompress.c` | `inflate.{h,c}`, `zstd.{h,c}` |
| `link` | A link's tables: names, symbols, sections, relocations | `link.c`, `x86_instruction.h` | `link.{h,c}`, `link_x86.h` |
| `import` | Reads objects, archives, libraries and the C library's linker scripts | `import.c` | `import.{h,c}` |
| `runtime` | Finds the C runtime's files | `runtime.c`, `runtime_paths.h` | `runtime.{h,c}` |
| `script` | A linker script's parse tree | `linker_script.c` | `script.{h,c}` |
| `response` | Arguments from `@file` | `main_response.c` | `response.{h,c}` |
| `write` | Lays out, patches and writes an executable | `executable.c`, `executable_impl.c` | `write.{h,c}`, `write_impl.c` |
| `options` | Options about the output | `linker_options.c` | `options.{h,c}` |
| `order` | The order of names that doesn't depend on lanes | `foreign_order.c` | `order.{h,c}` |
| `resolve` | Opens the inputs, resolves names, picks COMDAT groups | `foreign.c` | `resolve.{h,c}` |
| `unwind` | Prunes unwind records | `foreign_unwind.c` | `unwind.{h,c}` |
| `converted` | The types of a converted link, for `debug` and others before `convert` | parts of `foreign_link.c` and `foreign_unwind_link.c` | `converted.h` |
| `debug` | Debug sections, with their strings merged | `foreign_debug.c`, `foreign_debug_strings.c` | `debug.{h,c}`, `debug_strings.c` |
| `convert` | Makes a link of the resolved inputs | `foreign_link.c`, `foreign_link_lanes.c`, `foreign_unwind_link.c` | `convert.{h,c}`, `convert_lanes.c`, `convert_unwind.c` |
| `literals` | Merges strings and constants | `foreign_literals.c`, `foreign_constants.c` | `literals.{h,c}`, `literals_constants.c` |
| `gc` | Drops sections that nothing reaches | `foreign_gc.c`, `foreign_gc_link.c` | `gc.{h,c}`, `gc_link.c` |
| `place` | Where `INSERT` and an order file put sections | `foreign_place.c` | `place.{h,c}` |
| `relink` | `-r` | `foreign_relink.c` | `relink.{h,c}` |
| `driver` | A whole link, from its command line on | `foreign_driver.c` | `driver.{h,c}` |
| `daemon` | Keeps links in memory and patches them | `buster_ld_daemon.c`, `buster_ld_merged.c` | `daemon.{h,c}`, `daemon_merged.c` |

### The state of the optimizer and of C++

| Module | Is for | Today | Then, in `compiler/` |
| --- | --- | --- | --- |
| `opt_isa` | A target's features, a bit each | `c_wavefront_opt_isa.h` | `opt/x86_64/isa.h` |
| `opt_state` | The optimizer's options, and what it keeps for a unit | `c_wavefront_opt.h` | `opt/state.h` |
| `cxx_token` | The kinds of a C++ token | `cxx_token.h` | `cxx/token.h` |
| `cxx_words` | C++'s keywords by dialect | `cxx_words.h` | `cxx/words.h` |
| `cxx_state` | C++'s options, and what it keeps for a unit | `cxx.h` | `cxx/state.h` |

### Compiler

Today's files begin with `c_wavefront_`, but for `c_wavefront.c`.

| Module | Is for | Today | Then, in `compiler/` |
| --- | --- | --- | --- |
| `engine` | `WfEngine`, the tile, C's token kinds, failures, counters | `base.h`, part of `c_wavefront.c` | `engine.{h,c}` |
| `type` | C's types: the type word, structures, arrays, signatures | parts of `base.h` and `c_wavefront.c` | `type.{h,c}` |
| `predefs` | The predefined macros, made ready (generated) | `predefs_baked.h` | `predefs.{h,c}` |
| `numeral` | Numbers as they are written, and their pools | parts of `lex.c` and `base.h` | `numeral.{h,c}` |
| `scan` | Finds words, literals, comments and line ends in source bytes | parts of `lex.c`, `lower.c` and `base.h` | `scan.{h,c}` |
| `intern` | An identifier's number, and what it is bound to | `intern.c`, parts of `base.h` and others | `intern.{h,c}` |
| `object` | The ELF object: sections, symbols, relocations, unwind tables | parts of `encode.c` and `base.h` | `object.{h,c}` |
| `encode` | Micro-operations to machine code | `encode.c`, part of `base.h` | `encode.{h,c}` |
| `pp` | The preprocessor | `pp.c`, parts of `intern.c` and `base.h` | `pp.{h,c}` |
| `lex` | Source bytes to tokens | `lex.c` | `lex.{h,c}` |
| `lower` | Tokens to micro-operations | `lower.c`, `c17_cold.c`, `always_inline.c`, `decl_phrase.c`, `token_pairs.c`, `walk_expr.c`, `walk_body.c`, part of `base.h` | `lower.{h,c}`, `lower_c17.c`, and the others with `lower_` in front |
| `unit` | Compiles one file, stage by stage | `c_wavefront.c` | `unit.{h,c}` |
| `preamble` | Compiles many files, and keeps what their beginnings share | part of `c_wavefront.c` | `preamble.{h,c}` |
| `trace` | The tracing of `buster-wf` | parts of `c_wavefront.c` and `base.h` | `trace.{h,c}`, until `buster-wf` goes |

### Optimizer

Today's files begin with `c_wavefront_opt_`, but for `c_wavefront_opt.c`.

| Module | Is for | Today | Then, in `compiler/opt/` |
| --- | --- | --- | --- |
| `ir` | The SSA form, with its printer and reader | `ir.{h,c}`, `ir_text.c` | the same |
| `mop` | B2's machine operations | `b2_layout.h`, `vec.h` | `x86_64/mop.h`, `x86_64/mop_vec.h` |
| `verify`, `interp` | Check the IR, and run it | `verify.c`, `interp.c` | `verify.{h,c}`, `interp.{h,c}` |
| `recognize` | Finds loops for T1 and T3, and reports them | `t1.c`, `t3.c` | `recognize.h`, `recognize_t1.c`, `recognize_t3.c` |
| `b2_verify`, `b2_interp` | Check what B2 made, and run it | `b2_verify.c`, `b2_interp.c` | `b2_verify.{h,c}`, `x86_64/b2_interp.{h,c}` |
| `capture` | Keeps each function's tokens and names for B1 | `c_wavefront_opt.c` | `capture.{h,c}` |
| `b1` | C to IR, and inlining | `b1_sink_hdr.h`, `b1_common.c`, `b1_vec.c`, `b1_c17.c`, `b1_sink.c`, `inline.c` | `b1.{h,c}`, `b1_vec.c`, `b1_c17.c`, `b1_sink.c`, `b1_inline.c` |
| `b2` | IR to machine operations in registers | `b2.h`, `b2_order.c`, `b2_score.c`, `b2_edge.c`, `b2_soa.c` | the same |
| `enc`, `enc_wide` | Machine operations to bytes, one or sixteen at a time | `enc.{h,c}`, `enc_wide.{h,c}` | the same, in `x86_64/` |
| `emit` | B2's operations to those that `enc` takes | `emit.{h,c}` | the same, in `x86_64/` |
| `codegen` | A captured function to code in the object | `codegen.c`, part of `c_wavefront_opt.c` | `codegen.{h,c}` |
| `opt` | The end of a unit | part of `c_wavefront_opt.c` | `opt.{h,c}` |

**`verify`, `interp`, `b2_verify` and `b2_interp` stand in front of what they judge.** So the order itself keeps a
checker from using the code that it checks ([#5834](https://github.com/buster14a/buster/issues/5834)).

### C++

| Module | Is for | Today | Then, in `compiler/cxx/` |
| --- | --- | --- | --- |
| `cxx_text` | What C's lexer and preprocessor need to read C++'s text | `cxx_source.c`, `cxx_macros.c`, `cxx_clang_facts.h`, part of `cxx.h` | `text.{h,c}`, `text_macros.c`, `text_facts.h` |
| `cxx_names` | The unit's memory and its names | `cxx_names.c` | `names.{h,c}` |
| `cxx_tape` | The unit's tokens, one behind another | `cxx_tape.c` | `tape.{h,c}` |
| `cxx_index` | The index of the declarations | `cxx_index.c` | `index.{h,c}` |
| `cxx_print` | Prints both | `tools/wavefront/wf_cxx_print.c` | `print.{h,c}` |

### App

Today's files are in `tools/wavefront/`, the linker's two in `src/buster/compiler/`.

| Module | Is for | Today | Then |
| --- | --- | --- | --- |
| `cli` | The compilers' command line, and lists of units | `wf_cli.c`, `wf_manifest.c` | `compiler/cli.{h,c}`, `compiler/cli_manifest.c` |
| `opt_cli` | The optimizer's options, and its record of checked functions | `wf_opt_cli.c`, `wf_opt_record.c`, `wf_objrecord.h` | `compiler/opt/cli.{h,c}`, `cli_record.c`, `cli_objrecord.h` |
| `entry` | Each program's `main` | `wf_cc.c`, `wf_opt_cc.c`, `wf_cxx.c`, `buster_ld.c`, `buster_ld_client.c` | `app/cc.c`, `opt.c`, `cxx.c`, `ld.c`, `ldc.c` |

### What is on its way

**A new module gets a line at its place in the order.** Open work brings these:

| Module | Place | From |
| --- | --- | --- |
| `number`, the arithmetic of floating constants | before `engine` | [#6398](https://github.com/buster14a/buster/pull/6398) |
| `target`, the target's constants | before `engine` | [#6202](https://github.com/buster14a/buster/issues/6202), whose type table goes into `type` |
| C++'s and Rust's meaning of programs | an area of its own after the compiler's | [#6135](https://github.com/buster14a/buster/issues/6135) |
| `icf` and `gdb_index` | after `gc` and after `debug` | [the linker suite](linker-suite.md#later-steps) |
| `wire`, what the daemon and its clients send | before `daemon` | [#6391](https://github.com/buster14a/buster/pull/6391) |

## The shared state

`WfEngine` stays one structure in `engine.h`, since its layout is tuned. **A table belongs to the module that makes it
grow, a value to the module that it is about.** The `owner` lines name each group of fields. This counts the fields that
some module uses:

| Owner | Fields | What they are | Modules that write them besides, with how many | Modules that only read some |
| --- | ---: | --- | --- | --- |
| `engine` | 110 | The source text, the tile, the failure, the command line, counters, and what is kept for the preamble pool | unit 77, preamble 31, pp 24, cli 22, lower 15, entry 10, intern 8, lex 8, b1 6, cxx_text 5, encode 4, type 3, object 3, trace 3, codegen 3, capture 2, opt 2, cxx_tape 2, numeral 1, cxx_names 1, cxx_index 1 | scan, cxx_print, opt_cli |
| `type` | 30 | Tables of structures, members, arrays and signatures, and the numbers of long type extras | unit 23, lower 21, preamble 20 | trace, capture, b1 |
| `numeral` | 13 | The pools of integers and floating values | unit 12, intern 10, pp 10, preamble 9, scan 5 | lower, trace, capture, b1, cxx_print |
| `intern` | 53 | The tables that find a name, and by its number its spelling, binding, tag, visibility and assembler name | unit 51, preamble 21, pp 13, lower 13, capture 4, b1 1, codegen 1 | object, trace, opt, cxx_tape, cxx_index, cxx_print |
| `object` | 73 | Section contents, symbols, relocations, aliases and start functions | unit 59, lower 41, preamble 33, codegen 27, encode 13, b1 9, lex 1, entry 1 | capture, opt, cli |
| `encode` | 12 | Micro-operations, labels and jumps to patch | unit 9, lower 6, preamble 6, codegen 2 | trace, capture |
| `pp` | 143 | Macros, conditions, included files, and what is replayed of a header | unit 116, preamble 57, lex 7, cxx_text 6 | lower, cxx_tape, cli |
| `lex` | 12 | Raw literals, and where a skipped group stands | unit 9, preamble 4, entry 1 | lower |
| `lower` | 156 | Expressions, statements, the function at hand, initializers, and bodies that wait | unit 81, preamble 66, b1 28, capture 12, codegen 2, opt 1 |  |

- **`unit` writes 437 of them,** because it sets them up and clears them for the next file. **`preamble`** saves and
  restores many.
- **"Writes" includes handing out an address or a pointer** through which the receiver can write.
  `modules state WfEngine` prints writers and readers of each field.
- **What `WfEngine` holds by value** stands in `engine.h` in front of it, and so do five records that the preamble
  pool's notes copy. Their fields belong to their owners all the same.

The other shared structures:

| Structure | Owner |
| --- | --- |
| `WfOptCtx`, `WfOptUnitStore`, `WfOptFnDesc` | `capture`. But `b1_sink` and `tok_tail_dirty` are `b1`'s, `checking` is `codegen`'s, and `cfg` is `opt_state`'s |
| `WfOptCfg` | `opt_state`: the command line sets it, everybody reads it |
| `CxxUnit` | `cxx_text` 7, `cxx_index` 6, `cxx_names` 5, `cxx_tape` 4, and the options, which are `cxx_state`'s |
| `ForeignLink` | `converted`. `convert` fills it, `gc` makes a smaller one, and `debug`, `literals`, `place`, `driver` and `daemon` change parts |

## Uses against the order

**The 17 circles:**

| User | Uses | Why, and when it goes |
| --- | --- | --- |
| `resolve` | `daemon_cache_map` of `daemon` | A daemon keeps mapped inputs, and `resolve` asks it for one. `resolve` could be handed the function instead |
| `intern` | `wf_id_needs_dyn_line` of `pp` | Whether a word is `__LINE__`, or a macro with it, which the tables of words keep |
| `object` | `wf_flush_and_patch_tile` of `encode` | The last code has to be out before the object is written |
| `capture` | `wf_opt_forget_function_cold` of `codegen` | A function's name got another meaning, and `codegen` keeps what a call needs |
| `engine`, `encode`, `lower`, `unit` | 13 uses of `trace`'s functions, in `buster-wf` alone | They go with that program |

**The 188 hooks,** by user and owner:

| User | The optimizer's state | The optimizer | C++'s state | C++ |
| --- | --- | --- | --- | --- |
| `engine` | opt_state 1 | | cxx_token 1, cxx_state 1 | |
| `scan` | | | cxx_token 1 | cxx_text 2 |
| `intern` | | capture 3 | cxx_words 1, cxx_state 1 | cxx_text 6 |
| `pp` | opt_state 2 | capture 2 | cxx_token 1, cxx_state 5 | cxx_text 21 |
| `lex` | | | cxx_state 2 | cxx_text 5 |
| `lower` | opt_isa 2, opt_state 12 | capture 41, b1 55, codegen 1 | | |
| `unit` | opt_state 6 | capture 3, opt 2 | | cxx_text 4, cxx_tape 2 |
| `preamble` | opt_state 5 | | | |

Nearly all of `lower`'s 55 uses of `b1` are in the walk over expressions and statements that both paths share: the text
is `lower`'s, and in `buster-opt` it also makes B1's functions.

## What moves

1,026 of 8,523 definitions with a name: 285 functions, 229 inline functions, 352 macros, 119 types and 41 tables. The
rest keep their file, under its new name.

| From | To |
| --- | --- |
| `c_wavefront_base.h` | `type` 137, `pp` 126, `lower` 91, `intern` 52, `object` 23, `encode` 16, `preamble` 14, `trace` 11, `numeral` 10, `unit` 10, `scan` 7, `lex` 1 |
| `lane.c` | `arena` 126, `exit_helper` 50, `base` 1 |
| `c_wavefront.c` | `preamble` 40, `trace` 28, `pp` 6, `type` 4, `object` 3, `lower` 3, `intern` 2, `engine` 1, `encode` 1 |
| `c_wavefront_lex.c` | `scan` 57, `numeral` 27, `intern` 1, `pp` 1 |
| `c_wavefront_encode.c` | `object` 83 |
| `c_wavefront_intern.c` | `pp` 25, `unit` 1 |
| `cxx.h` | `cxx_text` 16 |
| `c_wavefront_opt.c` | `codegen` 8, `opt` 6 |
| `c_wavefront_always_inline.c` | `engine` 11 |
| `c_wavefront_lower.c` | `scan` 9 |
| `tools/performance/core.c` | `sha256` 7, `file` 1 |
| `foreign_link.c` | `converted` 7 |
| `foreign_order.c` | `resolve` 1 |
| `foreign_unwind_link.c` | `converted` 1 |
| `c_wavefront_pp.c` | `engine` 1 |

## The check

`tools/ci/modules.c` parses each program with clang's C library, so it sees what clang sees:

- **The syntax tree** has every use of a function, type, field, enumerator, table and variable, whichever header made it
  visible.
- **The preprocessor's record** has the macros that are expanded, but neither those inside another macro's text nor one
  that is handed to another by its name. So the tool reads these texts too. Each macro that a text names counts, whether
  anybody expands it or not.
- **A name that is made with `##`** counts for the file that expands it. If it is a macro, nothing reports it. Then
  every macro that fits the text's fixed part counts as used.

**The user of a name is who wrote it.** What a macro or an inline function uses counts for the module that defines it,
not for one that expands or calls it.

**It fails** on a use against the order that has no line, on a line that nothing needs any more, and on a file that no
line has. With the parent's table it also fails on a circle that wasn't there before.

```sh
llvm=PATH                         # with include/clang-c and lib/libclang.so
clang -std=c17 -O2 -Wall -Wextra -Werror -I$llvm/include tools/ci/modules.c -o build/modules -L$llvm/lib -lclang -Wl,-rpath,$llvm/lib
build/modules check               # about 3 s
build/modules check --before /tmp/parents-modules.txt
build/modules offers buster-wf-cc # what each module offers, by name, with its users and programs
build/modules state WfEngine      # each field with its owner, writers and readers
build/modules circles             # the lines that the table has to have
build/modules --self-test tests/ci/modules
```

**What it leaves out:** tests, and what stands in for the C library at the start (`wf_cc_start.c`). The table's
`outside` lines name them.

**What it can't see:**

- **A structure that is used without its name,** as in `sizeof(*p)`. The compiler then asks for the definition.
- **A pointer to a later structure** isn't a use inside an area, since a name is all that it needs. Between areas it is
  one.
- **A write through a pointer** that a function has kept. The place where it got the pointer counts as a write.

**CI runs it** from Mod 3 on for the base, and from Mod 4 and 5 on for their areas. Then it also looks at the `#include`
lines, once the headers are there. The library is 43 MB compressed and 207 MB on disk, and CI's toolchain leaves it out
today. One job restores it.

## How it was proven

### The trial

A script made the modules from today's code by the table: headers, internal headers, headers of hooks, and the `.c`
files.

| Program | Files | Each compiles alone | Tests with the program made of modules | As one file: today's machine code |
| --- | ---: | --- | --- | --- |
| `buster-wf-cc` | 47 | yes | the objects, messages and exit status of 1,035 units are the same | yes, 1,308 functions and 1,488 other pieces |
| `buster-wf-opt` | 62 | yes | the same at `-O2` and at `-O0` | yes, 1,954 functions and 2,192 other pieces |
| `buster-wf-cxx` | 47 | yes | `wf_cxx_check` | yes, 535 functions and 2,324 other pieces |
| `buster-ld` | 33 | yes | the suites of its clients and its daemon | yes, 429 functions and 977 other pieces |
| `buster-wf` | 46 | yes | not run: a test program itself, which includes the engine | not compared |

The units are SQLite, its shell, Lua, c-testsuite, `tests/wavefront`, 400 files of musl and the main files of RAD's
programs.

**It also corrected [the recipe of the one-file build](structure.md#build).** Clang's pragma mustn't cover variables
inside functions, or the program doesn't link. The document has the new form.

### The check itself

| | Result |
| --- | --- |
| Forbidden uses, two of each kind for each module in each program | 1,541 planted, all found. No permitted one of 1,994 was refused |
| One use swapped for another, so that no count changes | 16, all found |
| The oracle: a name is changed where it is defined, and clang's errors have to be at the uses | 990 names of all kinds in ten programs, no difference unexplained |
| `--self-test` | 170 cases, among them names made with `##`, nested macros and `offsetof`. Two walks with a planted fault, which both proofs have to notice |
| Faults planted in the tool itself | 79. The self-test finds all but one, which changes nothing |

### Open

- **The step's own pull requests** prove the same again, on the code of their day, and run the whole inventory.
- **Speed is not timed.** The machine code is the same, and so is its order in the file.
- **Build times are not measured** for the modules. Mod 4 and 5 compare them with their parents.
- **The trial's script** is no tool of this repository. Mod 3 to 5 need one that moves definitions, written in C.

## Evidence

[The record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/module-design-6269-2026-12-24)
has the complete lists by name for all programs and for each (what every module offers, its users, the state with its
writers and readers), the lists of both other variants, the scripts of the trial, and the results.
