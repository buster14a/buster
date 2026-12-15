# tape

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

The tape path ([#3743](https://github.com/buster14a/buster/issues/3743)) is a
second one-pass compiler for a plain `-c` of one C file, built for one core's
throughput. [Its design, its measurements and what it does not do
yet](../tape-path.md) are in its own document; this guide has the commands.
[Compiling by columns](../tape-columns.md) is the design measured after it
(statements batched by shape) and not built; [function bodies on more than
one thread](../tape-bodies.md) is the next, measured in emulation and not
built either; [the supply of the path's own code](../tape-supply.md) is the
third: three candidates, the hot code laid out by a trace measured in the
whole compiler, none built.

- `src/buster/compiler/c_tape.c` is the unit and its entry,
  `c_tape_try_compile` (`c_tape.h`), which takes the driver's request
  (`CTapeRequest`) and answers 0 with the object written, 1 with nothing
  written for a unit it leaves, -1 for an output error.
- `c_tape_base.c` is the contract between the two halves: the token kinds, the
  identifier table, the window of final tokens and `tape_refill`, and the
  arena.
- `c_tape_front.c` is the front: bytes to windows of final tokens (the block
  lexer, names, directives, macros, includes).
- `c_tape_cc.c` with `c_tape_expr.c`, `c_tape_asm.c`, `c_tape_values.c`, `c_tape_f80.c`, `c_tape_i128.c`, `c_tape_f128.c`,
  `c_tape_types.c`, `c_tape_x86.c` and `c_tape_elf.c` is the generator and the object's writer.
  `c_tape_cleanup.c` (the cleanup attribute), `c_tape_constants.c` (declarations' array sizes the folder leaves to the
  expression's engine) and `c_tape_vla.c` (variable length arrays, both in [Constants in types](#constants-in-types-4244)),
  `c_tape_builtins.c` (the builtins bound where they are first named)
  and `c_tape_pretty.c` (`__PRETTY_FUNCTION__`'s signature, spelled from the definition's tokens, #4345) are parts
  of it ([Builtins and attributes](#builtins-and-attributes-3817)), and so is `c_tape_typeof.c` (`typeof` of an
  expression or a type name, and `__auto_type`, read ahead of their specifiers: [the design](../tape-path.md#typeof-and-__auto_type-4249), #4249).
- `c_tape_pipe.c` is the pipe: the front on a thread of its own and the
  generator's view of its windows, where a compile asks for it (`--tape-pipe`).
  The generator then reads the pipe's view of the tape, whose own identifier
  table is empty and whose front is none, so `c_tape.c` poisons
  (`#pragma GCC poison`) for everything included after the pipe a tape's own
  table (`idents`: the unit's identifiers are `Tape.names`), the front's state
  (`TapeFront`) and the way to it (`tape_front_of`): a compile on one thread
  would pass with either, and only a piped one would read the wrong table or
  race with the front's thread. The inventory's row "Hold the tape path's
  generator to the pipe's identifiers" plants each in a copy of `c_tape_cc.c`
  that `-I` finds first: clang, with the build's flags, must refuse the unit on
  that name alone, and must compile the three plants with the pragma taken out
  of a copy of `c_tape.c` (about 2.5 s).
- `c_tape_g.c` is the same unit compiled a second time with
  `BUSTER_TAPE_DWARF` set: the path with `-g`, entered by
  `c_tape_try_compile_g`. `c_tape_dwarf.c` is its debug information's
  writer, and every hook that calls it is under that macro, so the unit a
  compile without `-g` runs has none of it
  ([Debug information](../tape-path.md#debug-information-3743)).
- `c_tape_stream.c` is the unit compiled a third time, with
  `BUSTER_TAPE_STREAM` set: the generator's second sink, which writes the
  typed stream Tier 1 reads (#4191, #3817's step 3). `c_tape_stream.h` has its
  hooks, each `((void)0)` in the other two units, and `c_tape_stream_sink.c`
  what they write; [its guide](tape-stream.md) has the rest and
  `test-tape-stream`.
- `c_tape_r.c` is the unit compiled a fourth time, with `BUSTER_TAPE_REPORT`
  set: the reporting variant (#4403, #3817's step 4), entered by
  `c_tape_try_compile_r` for a unit the plain one left with
  `CTapeRequest.out_bail_reportable` set. Its front keeps each token's place
  in the text and the inclusion it came from (`front_report_*`), and
  `c_tape_report.c` says the warnings it knows, as clang does
  ([What the path says](#what-the-path-says-4403)). Every hook is under that
  macro, so the unit a silent compile runs has none of it.
- `c_tape_wr.c` is the unit compiled a sixth time, with `BUSTER_TAPE_WALL`
  and `BUSTER_TAPE_REPORT` both set: the -Wall variant that reports (#4647),
  entered by `c_tape_try_compile_wr` for a unit the -Wall variant left with
  `CTapeRequest.out_bail_reportable` set. It says an unused parameter and the
  reporting variant's families ([-Wextra](#-wall-4250)).
- `c_tape_rg.c` is the unit compiled a seventh time, with `BUSTER_TAPE_REPORT`
  and `BUSTER_TAPE_DWARF` both set: the reporting variant with debug
  information (#4613, #3817's step 4), entered by `c_tape_try_compile_rg` for
  a `-g` unit the `-g` unit left with `CTapeRequest.out_bail_reportable` set.
  It says the reporting variant's warnings and writes the `-g` unit's
  object. It covers a plain `-c -g`, an `-S -g` of one file and each unit of
  a `-c -g` of several files; a `-Wall` command with `-g` and a link with
  `-g` stay the full pipeline's ([What the path says](#what-the-path-says-4403)).
  The seventh compile costs one more compile of the unit in every build, as
  `c_tape_wr.c`'s did; no compile pays for it at run time.
- `c_tape_test.c` and `c_tape_test_cases.inc` are `test-tape`;
  `c_tape_debug_test.c` and `c_tape_debug_test_cases.inc` are its `-g` half,
  `c_tape_report_test.c` and `c_tape_report_test_cases.inc` the reporting
  variant's (with `-g` too, #4613), and `c_tape_wall_report_test_cases.inc`
  the -Wall variant that reports.

## Compiling with it

Since #3820 a plain `-c` goes to the path first ([the driver's
paths](driver.md#a-plain--cs-paths-3820)). A unit it reads and leaves goes to
the full pipeline, so the path never changes whether a unit compiles or what it
prints: it leaves every unit the full pipeline would print anything for
([Strictness](#strictness-3820)). `--no-tape` (or `BUSTER_NO_TAPE`) sends the
unit to the full pipeline alone, the control. A unit whose only warnings are
`-Wshift-op-parentheses` the path writes itself and says the warnings, the
full pipeline's bytes ([What the path says](#what-the-path-says-4403)).

```sh
./build/compiler -c file.c -o file.o
readelf -p .comment file.o          # "buster tape" when the path wrote it
BUSTER_TEST_TAPE_BAILS=bails.txt ./build/compiler -c file.c -o file.o
./build/compiler -c --no-tape file.c -o file.o   # the full pipeline alone
```

`BUSTER_TEST_TAPE_BAILS=FILE` appends a line, the reason and the input, for
each unit the path leaves. With `-MD` and its kin the path writes the dependency rule itself, the full
pipeline's byte for byte (and a unit it leaves goes to the full pipeline with
them). `-Wall` goes to the path's -Wall variant (#4250, [-Wall](#-wall-4250)), which
leaves a unit wherever a warning -Wall turns on could be printed, as with `-Wextra`, `-Wpedantic` and `-Wformat=2`
(#4648), and the more groups #4648 takes (`check_driver_tape_taken`: `-WNAME` and `-Werror=NAME` of them, each
probe-verified implemented and printed-for) and the driver options with a value (`-Wframe-larger-than=` and its
kin, which the full pipeline prints nothing for); any other `-W` option but `-w` sends a unit to the full pipeline
before this path is tried.

```sh
./build/compiler -Wall -c file.c -o file.o   # the -Wall variant: the plain unit's object, or the full pipeline's
```

The driver's gate (`tape_eligible` in `check_driver_command`) names the options that send a command to the full
pipeline before this path is tried; #4251 takes them out a row at a time. It doesn't name the options
`check_request_refusal` refuses wherever code is emitted, by either path: the sanitizers, coverage, OpenMP,
`-fblocks` and an invalid `-fpack-struct=` value; `-fshort-enums`, `-fpack-struct` and `-fshort-wchar` it
doesn't refuse, both pipelines laying out by them. `-ffunction-sections` and `-fdata-sections` it refuses too,
but a single-file `-c` nothing else refuses is tried on the path first (below), and refused where the path
leaves the unit. Nor
`-fno-omit-frame-pointer` and `-mno-omit-leaf-frame-pointer`: the path's every function begins with `push rbp;
mov rbp, rsp` (`tape_cc_function`), which is what they ask. `test-tape`'s `tape_test_gate_options` holds both: the
refused options' commands write nothing and log no reason, and a frame pointer's command is the path's, each
function with its frame, and runs.

Standard input (`-x c -`) and `-o -` are the path's too (#4251). The driver hands it standard input's text
(`CTapeRequest.input_text`), the unit's main file `<stdin>` to `__FILE__`, `__BASE_FILE__` and its debug
information, its quoted includes looked for where the command runs, its object `-.o` by default and its dependency
rule the full pipeline's, which lists nothing for it; `-o -` writes the object to standard output, the file's bytes
(`tape_object_write`). A link's `-o -` stays the full pipeline's. A command that reads standard input keeps the
driver's arenas under `--tape` (its text doesn't fit the lean ones). `test-tape`'s `tape_test_standard_streams`
compiles both ways, with and without `-MD`, against the full pipeline's rules, and runs the objects.

Already-preprocessed input (a `.i` by suffix, never `-x c`'s) is the path's too (#4251), in the front's
preprocessed mode (`CTapeRequest.preprocessed`, `front_line_marker`): no predefines (and no `--predefines` file),
command-line macros, forced includes or builtin macros reach it, so a macro's name there is a plain identifier, as
the full pipeline keeps it, and the generator leaves the unit for the full pipeline to name it. Line markers
(`# NUMBER "NAME" FLAGS`) are taken as `#line` is, with flag 3's system-header region marked on the tokens that
follow it (`front_sys_note`); `#line` and `#pragma` keep their ordinary handling, and every other named directive
(`#define`, `#include`, a conditional) leaves the unit, whose directives the full pipeline still runs. A unit of
several inputs keeps its preprocessed ones on the full pipeline (`check_units_tape`), and a lane's cached compile
never takes one, whose snapshot carries an earlier unit's macro table. An assembly input (`.S`, `.s`) never
reaches the path: a single input goes to it only as C, and each of several by its own kind, so `options.assembly`
needed no term at the gate. `test-tape`'s `tape_test_preprocessed` holds the markers, a system region, the
identifier forms, `-x c`'s override, a warning at a marker, `-g -MD` against `--no-tape`'s rule, and a `.S` unit
the driver-assembler writes with no bail line.

An output file with other names is replaced, not written through (#4735): a hard link of the old object keeps it, a
source hard-linked to the output stays the source, and a symbolic link becomes the object with its target left alone,
as the full pipeline (`executable_open`) and clang leave them; a file of one name is written over in place.
`tape_test_output_links` checks the three. The object has the source's `STT_FILE` symbol, named as clang names it
(the path's last component, `-` for standard input), which `-S` prints as `.file`; internal symbols are of `DEFAULT`
visibility whatever their declarations ask; constant pointers (`T *const p = &x`, arrays of them, a block's `static`
one) with addresses are `.data.rel.ro`'s; `-g`'s compile unit names `DW_AT_addr_base` before its first address, the
order GNU readelf reads; and `-v` sends the command to the full pipeline, whose preprocessing prints its lines (#4738,
`tape_test_object_details` with `tests/tape/object-details/symbols.c`). Each FDE has a row at each epilogue (#4734):
`--cross-check`'s linked programs step through `tests/tape/linked/unwind-callee.c` an instruction at a time and
compare `_Unwind_Backtrace`'s frames there with the calls still open, with PIC and without, and clang's `-O0` object
of the same source as the control.

```sh
./build/compiler -c -x c - < file.c                 # -.o
./build/compiler -c file.c -o - | llvm-objdump -d -
```

`-fcommon` and `-fvisibility=` (`-fvisibility-ms-compat` too) are the path's (#4251), whose symbols are clang's. With
`-fcommon` a tentative definition of external linkage that nothing initializes is a common symbol at the unit's end
(`tape_object_finish`), its alignment its value, but a static, weak or thread-local one's or one in a named section;
an alias of one leaves, clang's error. With `-fvisibility=` a definition of external linkage without a visibility of
its own (an attribute's or `#pragma GCC visibility`'s) takes the option's, its common symbol's too; a declaration
keeps the default. Under `-fPIC` such a definition is reached directly once it is defined, as clang's is (its binding
is made direct at the definition, off the common path); a use before the definition, or through a later declaration,
stays a GOT load, which the link relaxes. `-S` prints a common symbol as `.comm` (`c_tape_assembly.c`). `test-tape`'s
`tape_test_layout_options` reads each symbol's section and visibility under six combinations and runs each program;
its loader places common symbols and relaxes `REX_GOTPCRELX` loads, as a link does.

`-fshort-enums`, `-fpack-struct[=N]` and `-fshort-wchar` are the path's and the full pipeline's (#4251).
Under `-fshort-enums` an enum's underlying type is the smallest integer type over its enumerators, as a packed
enum's is. `-fpack-struct` (1 bare, else N) caps every record's field alignment: it is `#pragma pack`'s initial
value on both paths, so a pop and a bare `#pragma pack()` reset return to it, as clang's do; the last
`-fpack-struct=N` decides over any bare spellings around it, as clang's driver takes it. A value that isn't a
power of two is refused by name (both pipelines lay out by log2 alignments; clang caps at any N). Under
`-fshort-wchar` `wchar_t` is an unsigned short (the predefines' `__WCHAR_TYPE__` says it to headers' typedefs)
and so are `L'x'`'s type and `L"..."`'s units; a wide character past 16 bits leaves the path for the full
pipeline's error. The tape front starts at the packing and the generator's enum, string and character typing
read the options (`CTapeRequest.short_enums`, `pack_struct`, `short_wchar`). `test-tape`'s `tape_test_abi_layout`
runs a program that weighs each layout the three move, under nine combinations, against clang's values.

`-fcf-protection` is the path's (#4251). With branch's protection every function begins with `endbr64` (clang leaves
it out of a static function whose address isn't taken, which a one-pass compile doesn't know before the unit's end),
its FDE's first advance past it, and a switch's table jump is `notrack jmp`; a body that calls setjmp's family (a
return an indirect branch reaches, where clang puts another `endbr64`) and an indirect goto leave. With either kind
the object has `.note.gnu.property` with `GNU_PROPERTY_X86_FEATURE_1_AND`'s IBT and SHSTK bits, after the
thread-local sections, whose headers are inactive (`SHT_NULL`) in a unit without thread-local objects; `-S` prints the
note and skips them. `test-tape`'s `tape_test_cf_protection` reads each object's note, entries and table jump and runs
it.

`-ffunction-sections` and `-fdata-sections` are the path's, on a single-file `-c` (#4251): at the unit's end
(`tape_object_split`, `c_tape_elf.c`) each function's code range and each named object's bytes are sliced out
of the one section the generator wrote them into a section of their own — `.text.<name>`, `.data.<name>`,
`.bss.<name>`, `.rodata.<name>`, `.data.rel.ro.<name>` — with clang's types and flags, their symbols at their
sections' starts and their relocations partitioned by the range each patches, so a `--gc-sections` link drops
an unreferenced function's and object's sections alike (calls of static functions, resolved in place while
`.text` was one section, are PC32 relocations against the callee now). The bytes no named object owns —
padding, the constant pool — stay compacted in the section they were written in, whose .text is empty under
`-ffunction-sections` and whose .data/.bss/.rodata are empty of named objects under `-fdata-sections`; string
literals keep `.rodata.str1.1`, an object in a section it names keeps that section, and a common symbol stays
common. Shapes the split can't make leave the unit, and the driver's refusal is the command's: debug
information (`-g`), a thread-local object under `-fdata-sections`, a weakref, a wide relocation. A link's,
several units', `-S`'s and `--scalar`/`--tier1` commands keep the refusal. `test-tape`'s `tape_test_sections`
reads each symbol's section under the four forms and runs each object.

`-fpatchable-function-entry=N[,M[,SECTION]]` is the path's (#4251): each function has N bytes of nops at its entry, M of
them before its symbol and the rest after it (after `endbr64` where there is one), and the object a section
(`__patchable_function_entries`, or SECTION) linked to `.text` (`SHF_LINK_ORDER`) with each patch area's address, as
one 8-byte entry a function. Clang writes a section a function, all of them linked to `.text` without
`-ffunction-sections`; the path writes one, which a link places alike (under it, each entry names its function's
symbol in the function's own section). The section follows the CET note in the
object's fixed order, the optional ones it hasn't before it inactive. A C99 inline definition's body, which the path
compiles under a local symbol and clang doesn't emit, has an entry too. More than 62 bytes before a function's
`push rbp` leave (its FDE's advance). `test-tape`'s `tape_test_patchable` reads the section and the entries under
four forms and runs each object.

`-fstack-protector`, `-fstack-protector-strong` and `-fstack-protector-all` are the path's (#4251). Each function keeps
a slot for the canary below its homes' saves, room for the canary's store after its prologue and for a check before each
return (nops), which the function's end fills where it asks for a protector (`tape_cc_guard_finish`): the store
(`mov r11, fs:[0x28]`), each check (`xor` with it, `jne` to a `call __stack_chk_fail` after the last return). Which
functions ask is clang's choice: -all's every one; -strong's one with a local array or record (a compound literal's or
a statement expression's too) or a local whose address is taken (`tape_cc_address`); -fstack-protector's one with an
array of bytes of 8 or more, directly or in a record. A record never addressed is clang's exception that the path
guards all the same. Two differences: clang's frame puts the arrays next to the canary, and the path keeps its
declaration order, so a scalar declared before an array lies between them; and a function past 4,096 returns leaves.
`test-tape`'s `tape_test_stack_protector` reads which functions each mode guards and runs them (its loader's
`__stack_chk_fail` a `ud2`); with `--cross-check` a program linked by clang aborts on an overrun.

`-fstack-clash-protection` is the path's (#4251): a function whose frame is a page (4,096 bytes) or more, known at its
end, has its prologue's `sub rsp` made a jump to a probe after its last return (`tape_cc_probe_frame`), which grows the
frame a page at a time, writing each, then the rest, and jumps back, as the full pipeline's loop does (clang unrolls a
frame of a few pages, and starts past 4,096). `test-tape`'s `tape_test_stack_clash` reads which functions probe and runs
frames of 20,000 and 200,000 bytes.

A standard before C99 and `-fgnu89-inline` are the path's (#4251). Before C99 `restrict` is an identifier, and so is
`inline` but in GNU's modes (`tape_idents_keywords`, as clang's keyword table has them); `-std=c89` and
`-std=iso9899:199409` compile `//` comments as clang does but for a `//*` before a file's first one (#4751), so a file
with a `//*` anywhere leaves the path, as one with a trigraph does where they are replaced. Under GNU's inline semantics (`CTapeRequest.gnu_inline`: `-std=gnu89`, `-fgnu89-inline`)
a plain inline definition is external and an extern inline one is the one not emitted (`tape_cc_inline_definition`);
any later file-scope declaration of such a name leaves. `test-tape`'s `tape_test_old_standards` covers each and runs
the units it writes.

`SOURCE_DATE_EPOCH` is the path's (#4251), which the self-host bootstrap sets. The driver reads it as the preprocessor
does and clang does (`check_driver_tape_epoch`: a complete nonnegative decimal integer whose time in UTC is in the years
0000 to 9999, at most 253402300799) and hands it to the path (`CTapeRequest.source_date_epoch`); the front spells
`__DATE__` and `__TIME__` of it in UTC, as clang does, and of the time of day in local time where it isn't set. An
invalid value leaves the command to the full pipeline, whose fatal error is clang's. `__TIMESTAMP__` still leaves.
`test-tape`'s `tape_test_source_date_epoch` holds a unit's date and time to clang's at three times, and three invalid
values to the full pipeline's error.

`-H` is the path's (#4251): the front records each file an `#include` entered below the main file, at its depth
(`front_shown_entered`; not one under `-include`, nor one a guard or `#pragma once` kept out), and the driver prints the
lines once the unit is the path's, a dot a level, a space and the path as opened, as the full pipeline's
`pp_show_include` does. Under `-H` the front also skips a file named by another path than its guard's (`./sub/../g.h`
after `./g.h`) by its device and inode (`front_shown_guarded`), as clang's multiple-include optimization does. A
command of several units with `-H` stays the full pipeline's, which prints a unit's lines at a time. `-M` and `-MM`
alone never reach the gate: they are `-E`'s action (`main_preprocessing`). `test-tape`'s `tape_test_show_includes`
holds the lines to `--no-tape`'s and to the text, with and without `-include`.

A `-c` of several inputs sends each of its C source files to the path on the
lane that takes the unit (#3817's step 2, [the driver's
paths](driver.md#a-plain--cs-paths-3820)): a unit's object is its plain `-c`'s,
and a unit the path leaves is the full pipeline's on that lane. The path keeps
no state across threads but its tests' own switches, so units compile at once;
on a lane its cache (`c_tape_cache.c`, #4599) keeps files' text, the preamble
and headers' preprocessed records from unit to unit, and a record is replayed
only where every name it read, stringified, pasted, undefined or tested is what
it was (#4686).

A command that links compiles its C source files by the path as well, and
links the objects from memory by the foreign objects' link (#3817's step 2,
[the driver's paths](driver.md#a-plain--cs-paths-3820)). A link of the path's
objects that fails is linked again by the full pipeline alone, so that the
command's errors and exit status stay that link's; `BUSTER_TEST_TAPE_BAILS`
gets a line for it too. A link with `-g` stays the full pipeline's.

```sh
./build/compiler main.c util.c -o program         # each unit by the path, then one link
./build/compiler --no-tape main.c util.c -o program
```

`--tape-pipe`, or `BUSTER_TAPE_PIPE` set to anything but `0`, puts the path's
front on a thread of its own, a few windows of tokens ahead of the generator
(`c_tape_pipe.c`), and asks as `--tape` does: for a compile that may use a
core's two hardware threads, or two cores. The object is the path's byte for
byte, with `-g` too, and a unit is left for the same reason. The generator
fills the unit's first window itself and starts the front's thread only where
the unit goes on past it (`BUSTER_TAPE_PIPE_ALONE_WINDOWS`), so a small unit
compiles as one thread does; a compile whose affinity holds it to one CPU
stays on one thread.
[What it measures and how it works](../tape-path.md#the-front-on-a-thread-of-its-own-3743).
`BUSTER_TEST_TAPE_PIPED=FILE` appends a line for each compile that asked for
the pipe: the generator's windows taken in place, behind kept tokens, as copies
and grown past their buffers (all 0 where it stayed on one thread), then the
input. Such a compile is a check's of the pipe's thread, so it starts the
thread before the unit's first window (`CTapeRequest.tape_pipe_thread`), as
`test-tape`'s forced compiles do: a unit of one window, which starts none
otherwise, runs through it too. Besides `test-tape`, every check that compiles by `--tape-pipe` says by
it whether it piped: `test-sqlite`, `test-sqlite-testfixture` and
`test-raddebugger` compile each unit the tape path wrote again by
`-c --tape-pipe`, which must write `--tape`'s bytes
([the harnesses](c-testsuite.md#sqlites-tests-146)), and the differential compiles every
file a third time so (below). Their negative cases set
`BUSTER_TEST_PIPE_FAULT=MACRO`, which the harnesses pass as `-DMACRO` to their
piped compiles alone, on stand-in sources that `#ifdef MACRO` changes.

```sh
./build/compiler -c --tape-pipe file.c -o file.o
taskset -c 3,11 ./build/compiler -c --tape-pipe file.c -o file.o   # one core's two threads on the 9700X
```

With `-g` (any option that asks for source lines) a compile goes to this path
too (#4262), which writes DWARF 5; `--tape`, which asked for it before, asks
nothing now:

```sh
./build/compiler -c -g file.c -o file.o
llvm-dwarfdump --verify file.o
```

`-S` of one C file goes to the path too (#3817's step 2), which prints the object it made as assembly
(`c_tape_assembly.c`, [the driver's guide](driver.md#-s-on-the-tape-path-3817)): clang assembles the text into
the object `-c` writes. With `-g` the text has the debug sections.

```sh
./build/compiler -S file.c -o file.s
./build/compiler -S -g file.c -o - | less
```

The object is the one without `-g` with `.debug_abbrev`, `.debug_info`,
`.debug_line` and `.debug_addr` added (`llvm-objcopy --strip-debug` of it is
that file). A unit the path leaves with `-g` goes to the full pipeline,
unless it left for a warning the reporting variant says, which the reporting
variant with debug information (`c_tape_rg.c`, #4613) writes as the `-g`
unit's object under `-w` ([What the path says](#what-the-path-says-4403)).
[What is in it, how it is made and what it costs](../tape-path.md#debug-information-3743).

The RAD Debugger's Linux build compiles each unity unit from its `build/` directory with `build.sh`'s
options (with `-g` or without). The design records which Buster revisions compiled them and how the resulting
programs were checked. [RAD Debugger results](../tape-path.md#the-rad-debugger-3743) Every correctness row builds
them with `-g -w` and compares the programs' runs with clang's build's (`test-raddebugger`,
[its guide](c-testsuite.md#the-rad-debuggers-programs-3880)).

```sh
F="-O0 -DBUILD_DEBUG=1 -mcx16 -I../src/ -I../local/ -D_GNU_SOURCE -D_USE_MATH_DEFINES -Dstrdup=_strdup -Dgnu_printf=printf"
./build/compiler -c --tape -w $F -DLNX_WM_ICON=1 $(pkg-config --cflags freetype2) ../src/raddbg/raddbg_main.c -o raddbg.o
./build/compiler -c --tape -w $F ../src/radbin/radbin_main.c -o radbin.o
```

### Frozen RAD Debugger inputs

The frozen archive is `raddebugger-tape-5b0d5f6.tar.gz` in the companion measurement record. Its SHA-256 is
`7ac4a66cce29160e6c4ce45a3ede1615bfab33452cb1c322c884011e5d687604`. [Frozen source bundle](https://github.com/buster14a/buster-performance/blob/5dd464c0abf2d4a15020b8626ac09a7b5a0067fc/docs/measurements/tape-rad-9700x-2026-12-01/raddebugger-tape-5b0d5f6.tar.gz) · [Measurement directory and checksum](https://github.com/buster14a/buster-performance/tree/5dd464c0abf2d4a15020b8626ac09a7b5a0067fc/docs/measurements/tape-rad-9700x-2026-12-01)

The bundle includes
the upstream sources and generated headers at `5b0d5f67a46af5fffa52322e95a116dabf393103`, the target
predefines and the external headers for all five builds. The source-only upstream tarball has SHA-256
`2e5aedf977d1547fddc4a75c3136eddc65e9df24c811c49451d8a48d2e12d01b`. [Pinned upstream source](https://codeload.github.com/EpicGamesExt/raddebugger/tar.gz/5b0d5f67a46af5fffa52322e95a116dabf393103)

From the measurement directory, extract and check the bundle. Set `compiler` to the absolute path of a Buster
Release executable. On the 9700X, export `EXCLUSIVE_OWNER`, `EXCLUSIVE_TITLE` and `EXCLUSIVE_LINK` for the
[per-run lock](benchpress.md#working-there). The helper checks the ELF producer. Pass `-g` after the output
path to exercise the debug writer.

```sh
sha256sum --check raddebugger-tape-5b0d5f6.tar.gz.sha256
tar -xzf raddebugger-tape-5b0d5f6.tar.gz
cd raddebugger-tape-5b0d5f6
sha256sum --quiet --check SHA256SUMS
for unit in metagen raddbg_server radbin radlink raddbg assets; do
    ~/buster-fast-bench/exclusive.sh taskset -c 2 ./compile.sh "$compiler" "$unit" "$unit.o" || exit 1
done
```

`assets` compiles a standalone C file containing the four original byte-array initializers from
`raddbg.meta.h`. Use the five unity units for full-build coverage. For timings, the bundle's `options.sh`
gives the exact arguments to pass directly to each compiler from `raddebugger/build`. `units.tsv` supplies
each unit's distinct input byte count for calculating GB/s. [Measured revisions and coverage](../tape-path.md#frozen-rad-workload-and-short-hexadecimal-integers)

## `test-tape`

```sh
./build/compiler test-tape
./build/compiler test-tape --cross-check
```

- **Programs.** 335 small programs, each a `long run(long)`, are compiled by
  the path with no predefined macros and no search directories, loaded in the
  test's own process (the object's allocated sections laid out, its `R_X86_64_64`,
  `PC32` and `PLT32` relocations applied, the code's pages made executable)
  and called. The expected results are frozen in `c_tape_test_cases.inc`: they
  are clang 23.1's for the same sources at `-O0` and at `-O2` with `-fwrapv`,
  each also run under clang's undefined-behaviour sanitizer when the table was
  made. New source fixtures live under `tests/`; a case's `source_path` reads
  them for both the ordinary and debug checks. A new case needs its result
  from clang the same way. A byte-array case crosses window boundaries,
  checks signed and unsigned elements and resumes at a designator after two groups of literals. Three of them are
  the front's macro plans and kept expansions (nested invocations that paste,
  arguments that are macros, a name defined after an expansion was kept): each
  check a plan's use makes was taken out in turn, and the program failed. The
  third (#3743) has an object-like macro met only inside other macros'
  expansions, whose expansion is kept once the engine is done with a use, copied
  at the next and made again after a name it met is defined, undefined, pushed
  or popped.
  One is 32-bit conditionals whose register keeps an upper half (a second
  arm's narrowed `long` already in the result's register, a negative constant
  first arm), widened by a store, a cast or a compare: each of the join's two
  marks taken out in turn, the program failed.
  Three are #4205, #4206 and #4207's: pointer arithmetic with a 128-bit
  index (`p + i`, `i + p`, `p - i`, `+=`, `-=` and subscripts both ways, of
  `__int128` and `unsigned __int128`), whose result is the pointer's type; a
  constant condition's arms converted as both make (`sizeof(1 ? 1 :
  (__int128)0)` is 16, `(1 ? -1 : 0u) < 0` is 0) at run time, in types'
  constants and in a static initializer; and hints' operands read without
  their code, so that `__builtin_assume(++i)` under `-w` leaves `i` as it
  was and `__builtin_expect`'s second argument runs nothing.
  Two are #4246's (`tests/tape/int128/overflow.c` and `shift128.c`): the generic overflow builtins with a
  128-bit operand or result beside narrower results and operands of the other signedness, and a typed builtin's
  constant 128-bit operand; and shifts by a 128-bit count, of 128-bit operands by runtime and constant counts, of
  narrower integers by runtime and constant 128-bit counts, and the compound forms.
  Six are #4294's: three compare-exchanges whose expected object is the compared object (a success leaves
  the desired value, and the failed-only store must not restore the old one), of one byte, of 8 bytes and of
  16 bytes through `cmpxchg16b`, which give 51 for 81 without the fix; and three that pin the failure's
  write-back of the current value to the expected object (scalar and 16-byte) and a 16-byte success that
  leaves a separate expected object alone. The generic `__atomic_compare_exchange` is a name the path doesn't
  make, so its unit leaves to the full pipeline, which stores the expected value only on its failure branch.
  Two are #4329's, compiled with warnings too: typedefs aligned below their
  types' alignment, their sizes, alignments and offsets (scalars, a
  `double`, vectors, records, arrays, a block's typedef), and loads and
  stores through them at odd offsets (xxHash's reads, a `__m128_u`-style
  member, a viewed record, globals, records by value); four refusals go
  with them.
  One is nine skipped groups whose long stretches open, hold and end comments
  before the lines that are their directives or are not (the scan passes such
  a stretch without following it and reads its state off the bytes before the
  line): it fails with a `/*` nearest the line taken for no comment, and with
  a stretch started inside a comment.
  Eight are what the RAD Debugger needed (#3743): vectors of 16, 32 and 64
  bytes through `nodebug` functions set aside (operators, casts, elements,
  `__builtin_shufflevector`, SSE to AVX-512 builtins), compound literals,
  statement expressions (`typeof`, `if`, `do`, a compare-exchange), `va_arg`
  of records in registers, atomics of 1, 8 and 16 bytes with rotates and
  popcounts, `#pragma pack(1)` with packed bit-fields, `_Alignas` and locals
  aligned past the frame, and `offsetof` with a variable index with
  `__func__` and empty asm barriers.
  Two are #3817's families: cleanup attributes (a block's end, returns of
  each class placed across the calls, break and continue out of nested loops
  and a switch, a specifiers' cleanup, register and const variables, a
  function with a result, a variadic one and one through `void *`: the calls'
  order is clang's), and the builtins bound late (float classification on each
  class of double and float, `fabs` and `fabsf`, fences, the alignment
  builtins on integers, pointers and arrays by constant and variable
  alignments, the generic and typed overflow builtins over mixed widths and
  signs, and each one's type through `_Generic` and `sizeof`).
  One is GNU C's labels as values: a static table of labels' addresses and one
  that isn't constant, a forward and a backward label's address in code, and
  computed gotos whose operand is a conditional, a sum, a comma and an
  assignment (the whole expression after the `*`). One is Lua's headers'
  ways: a function of `internal` visibility, and `__extension__` after a
  parenthesis and after `sizeof(`, where a type name could start.
  One is inline assembly as musl's headers have it: system calls of no,
  three and six arguments (the last through locals declared in `r10`, `r8`
  and `r9`), every atomic at 4 and at 8 bytes, `bsf` and `bsr`, the thread
  pointer and the empty barrier (eight faults planted in the table of
  templates that #4247 replaced each failed it). Another is inline assembly
  in general (#4247): fixed and chosen registers, named operands, a
  constant, memory through a pointer, a flag output, a matching input
  zero-extended, XMM and x87 operands (a vector's too, #4252:
  `main_unit_backend.c`'s MXCSR probes: 16 bytes, 32 where the unit's target
  has AVX and 64 where it has AVX-512F, as clang allows them (`tape_asm_vector`),
  moved by `tape_v_move` and printed as the register of its width; the runs of
  `tests/tape/selfhost/asm-vectors.c` and `asm-wide-vectors.c` check them), a
  local label and an asm goto; and
  `tests/tape/inline-assembly/general.c`, which the correctness row runs
  against clang's object, has the rest of what the path places. One is an asm goto within a cleanup's scope
  (#4247, `tests/tape/inline-assembly/cleanup-goto.c`): both edges, and returns, break and continue past the
  local. One is
  `typeof` of names (a variable's, an array's, which does not decay, a
  typedef's, with a declarator after it), aliases of a function, of an
  object and of a static function, and a protected function.
  Two are #4622's and #4623's (`tests/tape/typeof/declarators.c` and `nested.c`): `__auto_type` with pointer,
  function-pointer and array-pointer declarators, a const pointer among them, parentheses around the name or its
  pointers nested and several suffixes after them, several declarators (a later declarator naming an earlier one's
  object among them), `_Alignas`, attributes and a cleanup before
  it, a statement expression's own object of the declared name and a member of it; and `typeof` in enumerators'
  values, members' types and chains of `typeof`s of type names, in declarations, casts, compound literals and `sizeof`.
  `tests/tape/typeof/qualified-casts.c` has a `typeof` of an expression after `const`, `volatile` or both in a cast, a
  compound literal, `sizeof` and `_Alignof`, and after two qualifiers in `sizeof` and `_Alignof` (#4622,
  `tape_cc_typeof_qualified`: as many qualifiers as the frame's four-bit offset holds; a longer run leaves as
  before).
  `tests/tape/typeof/parameters.c` and `generic.c` have a `typeof` of an expression in a parameter's type (in
  definitions and declarations, a pointer's, a qualified one's, several in one list, a nested function pointer's,
  a typedef's function type, chains, an unnamed parameter) and in `_Generic` associations' types (#4622,
  `tape_cc_typeof_retry_declarator`, `tape_cc_typeof_generic_type`; a parameter's `typeof` naming an earlier
  parameter leaves, `tape_cc_typeof_param_named`).
  `tests/tape/typeof/nullability.c` has nullability qualifiers after `__auto_type`, bare and after its pointer, in all
  three spellings (`_Nullable`, `_Nonnull`, `_Null_unspecified`, matched by ident spelling: their kind,
  `TAPE_KW_RESERVED`, is a hundred reserved words'), with const pointers and a function-pointer declarator (#4622; the
  read-ahead scan takes one before the name only, the declarator loops skip it only after `__auto_type` itself, and
  a non-pointer deduced type leaves).
  `tests/tape/typeof/statement-leads.c` has a statement expression's `__auto_type` and `typeof` of an expression
  after an attribute, `_Alignas`, qualifiers, storage and `__extension__`, several declarators among them (#4622).
  Six are `long double` (`c_tape_f80.c`): arithmetic with constants in
  every form (a zero, a one and a negative zero, which load differently, a
  subnormal, the largest, hexadecimal, folded ones and folded NaNs);
  the six comparisons and the conditions over zeros, NaNs and infinities;
  conversions with every arithmetic type from objects, from registers and
  from constants (truncation toward zero, 2^63 and above for an unsigned
  one, one rounding where two would differ); arguments on the stack between
  ones that fill the registers, results, variable arguments past the
  registers, a parameter of another type; static objects, members, `++`
  and `--`, compound assignments through pointers, conditionals; and the
  records that hold a `long double`, whose functions are called a second
  time through pointers of the types their ABI classes imply (two words in
  two registers, eight words whose last two are the stack's, a result's
  address first), so that a class decided wrongly fails where a caller and
  a callee that agree with each other would not show it. (Such a case's
  result is clang's for the two halves compiled as two units, the callers
  with honest declarations of the other types: in one unit the casts are
  undefined behaviour, and clang at `-O2` gives its static functions other
  conventions.) 87 faults were
  planted in that code one at a time (each x87 opcode and operand order,
  each condition and unordered jump, each conversion's path, the constants'
  loads and folds, the arguments' and parameters' places, `va_arg`, the
  literal's range checks, the records' classes): the cases fail on 86, and the
  other one changes nothing that can be seen (the constants' pool keeps a
  spare first entry). What a hook costs the units that have no `long
  double` is counted too: the generator alone on `sqlite3.c`'s tokens
  under callgrind, by function and by line, and with one hook taken out at
  a time (the record's `var.py`); the first version cost a million
  instructions there, in four places that are behind the rare paths now.
  Count again after a merge with `main`: with the RAD Debugger's frames in
  the expression loop too, the `++` helper's call cost that loop 0.4 M
  until the helper was marked cold, though neither side's count had moved.
  One is packed records probed the same way: two whose
  members are at their types' alignments (a register, two vector registers),
  one with a member off its alignment (memory) and a packed union.
  One is a transparent union of pointers (glibc's `__SOCKADDR_ARG`): a
  function whose parameter is the typedef's is called with a pointer of each
  member's type, through a pointer to a function that takes the pointer
  itself, and passes its parameter on. One is vectors of 32 and 64 bytes,
  declared as aligned as they are large (`immintrin.h`'s way), passed to and
  returned from functions: the earlier vector program passes only 16 bytes
  to a function, and a rule about records aligned past 16 bytes, to which a
  vector is a record, once took every RAD Debugger unit from the path
  without a test failing.
  Three are what musl's last small units needed: a record or an enum
  defined where a type name is read (the bit casts of its `libm.h`,
  `((union { float _f; u32 _i; }){ f })._i`, `sizeof` of a struct with a
  tag used afterwards, an enum in a cast, a struct in a compound literal);
  compound literals of scalar types (their values, their addresses, one
  assigned to, a pointer's, a `long double`'s, an enum's defined in the
  literal's own type name, a statement expression's `int v = { x }`); and
  a function's name in parentheses (`int (getc_unlocked)(FILE* f)`, written
  so where a macro of that name takes arguments), with a parenthesized
  array and pointers to functions beside it, which must stay what they are.
  One is a statement expression's `if` or `do` under a value the expression
  around holds in a register (glibc's `assert` in a store's right side, a
  retry loop's value added to a product, a call's earlier argument, its
  callee, a `double`, an arm that runs out of registers): the value must
  leave its register before the branch, on every path. Each `if`'s shape runs
  twice, with the arm's call made and then without it, so that a spill made
  in the arm alone leaves the first run's value in the slot and the result
  is wrong without a crash.
  One is fixed registers evicted in a row (a 128-bit multiplication's `rax`
  and `rdx`, a record copy's `rdi`, `rsi` and `rcx`, a clear's `rdi`, `rcx`
  and `rax`): twelve shapes, each an initializer of its own so that what
  waits in registers is its own operands alone (a remainder in `rdx`, four
  to seven sums before a compound literal of 256 bytes or a record's
  assignment, an operand's own address in a register the routine evicts). A
  value moved out of one of the registers must not land in one evicted a
  moment before.
  One is integers converted to `float` with one rounding, as `cvtsi2ss` and
  `cvtusi2ss` make it (#4208): signed and unsigned 64-bit constants just
  above, at and below the midpoints between two floats, past a `double`'s 53
  bits, folded in code and in static initializers and converted at run time.
  One is the NaN builtins' payload strings, read as clang's `getAsInteger`
  reads them (#4209): decimal, octal (`0o` or a leading 0), binary and
  hexadecimal, masked below the quiet bit, of a `float`, a `double` and a
  `long double`.
  One keeps a condition's flags across an earlier address's spill (#4237):
  `?:`, `&&` and `||` after global, member and parameter addresses with
  positive, negative or zero displacements, their short-circuit side effects,
  and a plain compare made a value with all eight temporary registers held.
  The callees read the pointed-to objects too, so both the address and the
  condition must survive. Spills form a pending address with `lea` before
  storing it; they never add its displacement in the frame and overwrite flags.
  One is `__builtin_isnan`, which glibc's `isnan` is and SQLite's configured
  build calls: of a `float`, a `double` and a `long double`, of a NaN made
  at run time, an infinity and plain values, as a condition, as a value,
  negated, in `&&`, `||` and `?:`, and under a value waiting in a register.
  Two are #4253's: `__builtin_clear_padding`'s bytes dumped after a fill of
  `0xff` (holes, trailing padding, named and unnamed bit-fields, a zero-width
  separator, unions whose members cover each other's padding, a packed
  record, nested records, an array of 3000 through the loop and small ones
  unrolled, an enum, a vector, a complex, a volatile
  record and a `long double`'s tail), and `__builtin_addressof`'s (a
  dereference, a member, an array's pointer to itself, a decayed parameter
  array, a function and its dereference, a string literal, a compound
  literal, a volatile and a void dereference, under `-w` for
  the last one's warning).
  One is what `-w` turns off, with one vector type under two typedefs. The
  programs are compiled with `-w`, as the RAD Debugger's units are, and
  this one has the three warnings [the checks let pass there](#strictness-3820):
  a statement's value without an effect, a comma's left operand without one
  and an object compared with itself, each in a function, in a `for` and in
  a statement expression. Beside them a `const v2*` is passed where the
  parameter is a `const v2u*`, the same vector aligned otherwise (`__m128i`
  and `__m128i_u`, which `_mm_loadu_si128` takes), directly and through
  pointers to functions. Each check's gate taken out in turn, the path
  refuses the program.
  One is static tables whose entries are one token each, which the
  generator reads without its expression engine
  ([what that is for](../tape-path.md#static-tables-entries-3743)): integer
  constants, numbers with a suffix or past an `int`, and enumerators, into
  bit-fields of units of 1, 2 and 4 bytes at their widths' edges (a packed
  record's too), into integers, a `double`, a `float` and a pointer; rows in
  braces, a row written flat, designators, and a last entry without a comma.
  One row is of entries that are not one token (an operator after the
  first, parentheses, an array's name), which the engine still reads; its
  `0` for a pointer comes after a negated entry, whose shape it must not
  take. One is packed static rows of nine bytes whose bit-fields' units of
  2 and 4 bytes lie at every byte of an 8-byte word in turn, some crossing
  into the next word. One is function-like macros whose `#define` lines
  are read where they are first used
  ([why](../tape-path.md#function-like-macros-read-where-they-are-used-3743)):
  in an `#if`'s line, in another's body and as another's argument; a body
  naming a macro defined after it; one defined twice the same, one
  undefined and defined again, one put away and given back (`push_macro`,
  `pop_macro`); one asked of `#ifdef` and never read; one of no
  parameters; a line spliced three times; and two never used, one with a
  number the front doesn't take. Defined in the program's own file they are
  read at once; the lazy macros' test below has them in system headers.
  Two are names the identifier table must tell apart
  ([why](../tape-path.md#the-identifier-tables-hash-and-growth-3743)):
  forty enumerators of 19 bytes with the same first 16, and pairs of 32 to
  100 bytes the same but for their last two bytes, within and past the 32
  bytes the hash takes and the 80 the lexer compares itself; and six
  thousand enumerators of 26 bytes with the same first 16, pasted by
  macros, so that the table grows while they are made, sixty of them
  looked up by the lexer after. One is static rows whose entries are
  written in runs
  ([why](../tape-path.md#static-rows-entries-written-in-runs-3743)):
  bit-fields of every unit size, signed and unsigned, a `_Bool`'s and an
  enum's, at their ranges' ends, and integer members, with what stops a run
  among the rows: an operation, a designator, a negative number, an array
  and a record member with braces and without, a short row, a trailing
  comma, and rows without braces; and a `_Bool` member given 2, which it
  holds as 1. One is X-macro lists the engine reads
  ([why](../tape-path.md#an-x-macro-lists-names-pasted-and-its-plans-markers-3743)):
  entries of names and numbers, an argument in parentheses, more than 16
  tokens, a variadic X, an argument that is a macro's name, names of 62, 63
  and 64 bytes pasted, pastes that make keywords, an entry a `)` follows,
  and an X of no parameters. One is the white space of expansions a `#`
  spells through a second macro
  ([why](../tape-path.md#a-bodys-tokens-copied-as-runs-3743)): empty
  arguments at either end and in the middle, parameters with and without
  white space around them, and `##` operands. One is a narrower integer
  shifted by a 128-bit count known at run time (#4246,
  `tests/tape/int128/shift-count.c`): `<<` and arithmetic and logical `>>`
  of signed and unsigned char, short, int and long by unsigned and signed
  128-bit counts of 0, 31, 32, 63, 64, 127, 128, 2^64+1 and 2^64+65 from a
  table, a parameter and a global, and by compound assignment, whose
  results are clang -O0's and -O2's masked shifts (a count past the width
  is undefined in ISO C; the hardware masks it to 31 or 63).
- **Volatile accesses** (#4196, #4279, #4280, `tape_test_volatiles`). Programs are each
  given a volatile object's address, and each access the C program makes must
  be one instruction's at the object's own width: a value discarded (`(void)*p`,
  an expression statement, a comma's left operand, a statement expression's,
  a constant condition's arm), narrowed by a cast, an argument, an initializer
  or a return, tested (`if`, `!`, `==`, `&&`, `||`, `do`-`while`, `switch`), a
  record's member and a volatile member, two bit-fields of one 32-bit unit,
  `float`, `double`, `long double`, a pointer and `__int128` (two 8-byte
  halves), and discarded and used assignments, compound assignments and
  increments. A used assignment keeps its converted result without rereading
  the destination: a register or immediate for ordinary scalars, an
  unqualified temporary for bit-fields, long doubles and 128-bit values.
  The assignment regressions under `tests/tape/volatile-assignments/` cover
  narrowing, signedness, boolean and floating conversions, a volatile pointer,
  prefix and postfix results, and explicitly volatile bit-fields in ordinary,
  packed and union records. Their discarded reads are checked too. A result can't tell a narrower read, so the test counts: the
  object lies at or across a page kept `PROT_NONE`, each fault there is
  counted as a read or a write (the fault's error code), the page is opened
  for that one instruction (the trap flag stops the program after it) and
  closed again. Each program runs five times on the same bytes: with the
  object within the page, with only its first byte in it and with only its
  last (each access counted, so it covers both ends), and just after the page
  and just before it (none counted, so none is wider); the bytes around the
  object stay as they were. The counts and results are clang 23.1's at `-O2`,
  and `--cross-check` checks clang's object and the full pipeline's
  (`--no-tape`) against them too. Against the path before #4196 21 of them
  fail. The bit-field regressions under `tests/tape/volatile-bitfields/`
  also place runs beside ordinary members: byte, short and int units, signed
  fields, unnamed fields, zero-width separators, union alternatives, and
  3-, 5-, 6- and 7-byte runs. Reads and writes must stay within the run.
- **Volatile local initializers** (#4283, `test-checker-driver`'s
  `check_test_driver_volatile_initializers`). A volatile local array or struct
  of scalars, none a bit-field, that a braced list initializes isn't cleared
  first: each entry's store is its element's only write, and at the walk's end
  each element no run of its track covers (`TapeInitTrack`'s log and its last
  run) is zeroed by one store of its own width, a struct's padding by
  `tape_cc_zero` (`tape_cc_init_volatile_zeros`). Any other volatile
  aggregate (a union, a bit-field, nested aggregates) and a list that leaves
  more than 64 elements zero leave for the full pipeline, which zeroes them in
  the same way ([the checker guide's initializers](../c-checker.md)). A string
  literal's array and a non-volatile record's volatile members are written as
  before.
- **Search directories.** Five directories of real files, searched in
  turn ([what their lists are for](../tape-path.md#the-units-files-3743)).
  Two names that are nowhere have every directory listed or given up on,
  and then come the names whose answers a list must leave as the kernel's:
  a file only the last directory has; one under a subdirectory that an
  earlier directory has too, empty; one that two directories have; one
  reached through `..`; one in a directory whose two names differ in case
  only, and one in a directory of 4,100 names, neither of which is
  trusted; a name asked of `__has_include` and then included; a name in
  another case; a name with a byte past ASCII, which no list answers for;
  and two headers large enough to be mapped, one of exactly 64 KiB and
  one that includes it in its middle, stringifies a parameter after it and
  ends without a newline. Two of the headers, one of them mapped, define
  function-like macros that are read where `run` uses them. The program must run with its frozen result,
  and the lists must have answered exactly nineteen questions: a directory
  wrongly trusted or never listed changes the count. A directory asked of
  `__has_include` must leave the path.
- **Lazy macros** (#3743). A system directory with a small header and one
  the front maps. The program of function-like macros above, its definitions
  split between them, must give the same result where they are read at first
  use; one has a line its 64-byte scan must cross on a splice. A program of
  object-like ones must give clang's result: read in an `#if`'s line, as the
  empty name a `##` makes, as a plan's arguments and many times in a segment
  after a first read made them one token; an alias, an empty one, one of its
  own name, one spliced after its name's space, one defined twice the same
  and one undefined and defined again. Two must be read at once and leave:
  one with its body right after its name, and one whose name a splice joins
  to the next line's bytes. A comment over two lines in a macro's line must
  be read at once. Lines with block comments must give clang's result
  ([why](../tape-path.md#system-headers-define-lines-with-comments-and-defined-again-3743)):
  used and unused, before the body, two on a line, an empty one, a
  function-like macro's, a splice after one; and those with a `/*` inside or
  a byte past ASCII, read at once. So must macros defined again: the header
  included twice with a macro read between, another body for an unread one,
  a function-like macro for an object-like one, and one `#undef`'d whose
  name is then a variable's. So must a run of `#define` lines in every form
  ([why](../tape-path.md#a-run-of-define-lines-a-new-names-bytes-a-plans-room-3743)):
  a tab after `define`, white space before and after the `#`, an `#undef`
  and an `#ifdef` in the run, a line read at once inside it, a header whose
  last line has no newline, and a run in the unit's own file; a `#defineX`
  in a run must leave. Conditions read straight from their lines must give
  clang's result ([why](../tape-path.md#if-lines-of-simple-terms-3743)):
  `defined` with and without parentheses, `!` and `!!`, names that are no
  macro, macros of one integer of each form and lazy ones, each comparison
  at equality, `INT64_MAX` both ways, `||` and `&&` together, an `#elif`
  chain, and the lines the full path reads next to them; and so must those
  whose tokens are made from the text
  ([why](../tape-path.md#if-lines-the-simple-reading-leaves-3743)):
  parentheses, the arithmetic, shift and bitwise operators, unary `-` and
  `~`, `?:`, an unsigned difference that wraps, comments between and after
  the tokens, a splice, a line ending in a carriage return and `defined` of
  a macro beside parentheses. A condition with an octal number's digit 8
  and one with a splice inside a name must leave. Plans whose expansion
  holds a `#` of a marker, a `__LINE__` and a `__FILE__` must give clang's
  result ([why](../tape-path.md#plans-whose-expansion-holds-a--a-__line__-or-a-__file__-3743)):
  glibc's assert's two forms through wrappers, a variadic one, a header's
  plan used in another file, uses over several lines and a splice before
  the `)`, escapes and a comment in the argument, macros' names in it,
  `#line` between uses, and a `__LINE__` pasted. Four units must leave: a
  spaced splice, a header's macro defined again with another body in the
  unit's file, one used with an argument too few, and an unused one whose
  `#` stringifies no parameter.
- **Symbols.** A unit whose functions' symbols must be what their
  attributes say: `internal` and `hidden` are `STV_HIDDEN`, `protected` is
  `STV_PROTECTED`, the plain one the default, all global; a weak alias is
  weak and has its target's place, size and section; an alias written before
  the declaration's type, of a function whose symbol an asm label renames,
  finds it by that name.
- **Trigraphs.** Where they are replaced (`-std=c99`'s way) a unit that has
  one is left: each of the nine, after 0 to 139 bytes of a comment (every
  place in a block of the check's 64 bytes) and as the text's last bytes; a
  `??` that starts none, and every such unit where they are not replaced, is
  compiled. The check with pairs across a block's end missed fails it.
- **Line comments.** The lexer's blocks take a line comment as a mask (#3743);
  comments of 0 to 139 bytes from one place in their line, then one of 37
  bytes from each of 64 places, so that a comment's start and end fall at
  every place in a block, in each shape the mask must leave to the events: a
  splice (a backslash before the newline, or before a carriage return and the
  newline) carries it on to the next line, a `/*` in it opens nothing (`//*`
  too), a `*/` in it closes nothing, a carriage return before its newline; in
  `#define`'s line, plain, spliced and with a `/*`; as the text's last bytes
  with no newline. `run` must give what clang gives, and a backslash with a
  space before its newline must leave the unit
  (`a backslash and its newline apart`). The comments of 0 to 69 bytes and the
  64 starting places run again with a function after them, so that the text's
  end, an event, is in no block of theirs and the runs of plain blocks
  (`front_lex_plain`) take them; and a comment the general loop opens (a block
  comment before it) runs on into a run of plain blocks, after 0 to 69 bytes
  of indentation, where its rest, letters, must be no name.
- **Digraphs.** The lexer's runs of plain blocks (#3743) test for them as
  `front_digraph` does: each of `<:`, `:>`, `<%`, `%>` and `%:` after 0 to
  69 bytes of indentation, every place in a block of 64 bytes and across its
  end, with a function after it so that the text's end is in another block,
  must leave the unit (`a digraph`); a `<` before a space, a `?:` and
  remainders at the same places must be compiled, with clang's values.
- **Windows.** Every such object is compiled again with the front's windows at
  {1, 1}, {7, 3} and {64, 5} tokens (new tokens a refill, raw tokens a
  segment) and must be the same bytes: the generator may not depend on where
  a window ends. The first two of those compiles also take their huge pages
  a set way each, whatever the system's mode (a span that asks for them, a
  span mapped afresh that asks for nothing), as the generated unit's two
  compiles do: an object may not depend on how its tables got their pages.
  The last is compiled as a small unit (`front_small_unit`, #3820) whatever
  its main file: its tables start at a small unit's sizes and grow.
- **Orders.** Three units whose functions `first` and `second` have the same
  statements in another order: the object's symbol table must give both the
  same size. A statement's code may not depend on the statement before it; a
  temporary's register left taken by one shows as another register, whose
  encoding has another length, in the next. (A conditional's second arm that
  divided did that until its first arm's register was freed for the second
  arm's code: two of the three fail on the generator before.)
- **A generated unit** of 1,500 functions in four shapes, some sixty thousand
  tokens, crosses the windows of the path's own size; the test computes the
  result `run` must give.
- **The census's unit** (#3820): 448 functions that take a local's address
  through one to five parentheses (`&(((v)))`, `(&(u))[0]`) or read an
  element or a member through them (`&((base + 2))[0]`, as Lua's
  `&((base + i)->val)` does, and `&(n)->second`, as its `&(ra)->val`), each
  after 0 to 63 empty statements, so that the `&` and its name fall at every lane of
  the scan's blocks of 64 tokens and across their edges. A name the
  census missed would be a home whose address is taken, which leaves the
  path; the test computes `run`'s result.
- **The census's rules** (#3743), by the homes they leave: a rule that only
  loses a home, or chooses a name that takes none, breaks no code, so the
  test reads each function's prologue: the registers it pushes after `rbp`
  (the homes taken) and the nop that the saves of chosen names no declaration
  took were cut to (the names chosen). At each of 64 places, again by empty
  statements: `a & b` takes no address (the token two before `b` ends an
  operand), `struct pair s` is a record's object (the token two before `s`),
  and `&(n)->second` leaves `n` its home (the token two after it). Once
  each: a name named twice is no candidate and one named three times is; a
  body that calls `setjmp` has no homes; an object of a typedef's type no
  register holds and a parameter of such a type are not chosen; of six
  candidates, and of eighteen, the five named most are chosen wherever the
  others are declared (`_Alignas(16)` lets those take no home, so choosing
  one shows as a save cut); in a body of 260 names, one named three times
  among the first six is chosen (a count of the names left that kept its
  low bits would stop before them).
- **Tables that grow** (#3743), in units of small main files, whose spans are
  of base pages: 111,110 names that macros paste grow the identifier table
  three times, from its block in the front's heap through both of its spans
  (65,536, 131,072 and 262,144 slots), and a local array without a size whose
  40,000 elements the generator holds to count them grows the tape past its
  first room of 49,152 tokens. Each is compiled at the path's windows, then
  with spans that ask for huge pages, with spans mapped afresh at windows of
  {333, 47}, and with no huge pages (a busy host's compile, at {64, 5}): the
  same bytes each time, and `run`'s frozen result.
- **The pipe** (#3743, `c_tape_pipe.c`). Every object above is compiled again
  with the front on a thread of its own, at the path's windows and at each of
  the others, and must be the same bytes; so is every `-g` object below. Each
  is compiled twice that way: as the path pipes it, the thread started once
  the unit outlasts its first window, and with the thread from the first
  window (`CTapeRequest.tape_pipe_thread`), so that a unit of one window still
  runs through the thread. Every refusal must leave as one thread does at the
  path's windows, and for the same reason, at those windows and at windows of
  one token, where the front is still at work when the generator leaves: on
  one thread, piped as the path pipes it, and with the thread from the first
  window. Four units are for the ways the generator takes a window: an
  initializer of 3,000 elements written out, which the generator holds across
  windows (more tokens than a buffer has room for before its window, so the
  generator reads copies); the same unit with the pipe's bound on held tokens
  made 4,096, which must leave for that reason with the front's thread stopped
  in the middle of the unit; one expansion of 40,000 tokens behind a few held
  ones (a window grown out of its buffer); and 1,500 strings and 1,500
  floating constants, whose tables grow and move while the generator reads
  windows published before. A unit of ten small functions, one window at the
  path's windows, compiled piped must start no thread and take no window from
  one; at windows of one token it must start one, and with the thread from the
  first window, one. The test counts the threads its piped compiles started
  and the windows they took in place, behind kept tokens in a buffer's room,
  as copies, and those the front had grown, prints the five and fails where
  one is zero. Where the test may run on one CPU alone no compile is piped,
  and its line says so. Twelve faults planted in the pipe each failed the
  test: a token short in the room's copy and in the scratch arrays' copy, a
  window given back before the generator has read it, a grown window taken for
  its buffer, each of the three tables read at the first window's place, the
  bound applied a window late, a unit of one window starting the thread, the
  first window the thread publishes a token short, and a thread that can never
  be had (the unit held past the pipe's bound then compiles). A ring told it
  may fill one window fewer, which only slows the pipe, passed. Under
  ThreadSanitizer (`BUSTER_SANITIZER=thread ./build.sh --config Release`) the
  test and a piped generated unit of 221,350 tokens report nothing (a piped
  `sqlite3.c` did too before the thread's start moved); a window's descriptor
  written after its publication, planted, reports 165 races, and the thread's
  first window set after the thread is created, 34. CI's runs this test so
  too: the thread configuration of the hosted `vector` row (merge-queue,
  daily and dispatched runs, not pull requests) runs the inventory's row with
  the instrumented compiler on its 4 CPUs, unpinned, so the test pipes there,
  and nothing in that row excludes it. Merge-queue run 47577710261's thread
  draw that ran it (job 145855065893) passed in 68.3 s and printed the pipe's
  line, 30,012 windows taken in place. The harnesses' and the differential's
  piped compiles (above) run in the same rows.
- **The driver's order.** Where the test runs in the compiler itself, command
  lines by the driver, each in a child of the test's, on a unit the path
  leaves (an asm statement whose template moves to another section, #4247): a plain
  `-c` gives this path's log of reasons a line and the object is the full
  pipeline's; `--no-tape` gives the log nothing; `-MD` gives it the line and the
  full pipeline writes the rule's file; `-g`, `--tape -g` and
  `-ggdb` give it the line (#4262), and `--no-tape -g` nothing.
- **`-g` by default** (#4262, `tape_test_debug_options`). A unit the path
  writes, by the driver with each option that asks for source lines in the
  DWARF buster writes (`-g`, `-ggdb`, `-gdwarf-5`, `-gmodules`, and `-g` with
  `-gz`, `-gz=zstd`, `-gno-column-info`, `-gembed-source` or `-gstrict-dwarf`):
  each object is the path's, plain `-g`'s byte for byte (the full pipeline
  also writes plain `-g`'s object for each), has `.debug_info` and runs;
  `-g -g0` is the plain object. The levels, versions, split DWARF and pubnames
  spellings buster does not write (`-g1`, `-g3`, `-ggdb1`, `-ggdb3`,
  `-gline-tables-only`, `-gmlt`, `-gline-directives-only`, `-gdwarf-2`/`-3`/`-4`/`-6`,
  `-gdwarf32`/`-gdwarf64`, `-gcodeview`, `-gsplit-dwarf`, `-gpubnames`,
  `-ggnu-pubnames`, #4909) are refused as unsupported options. `-S -g` prints the path's text with its debug sections, and `-c -g`
  of two files writes each unit's object by the path with its own. The path's
  log has no line for any of them.
- **A lane's units** (`tape_test_lanes`, `tests/tape/lanes/`). One
  `-c --lanes 1` of several units compiles them in turn on one lane, each
  from the state its lane's cache keeps (`c_tape_cache.c`): two units with
  128-bit division, `__float128`'s helpers, a constructor and a named
  section's counter, in both orders, and three whose header declares a placed variable after each
  unit's own, so that the third may replay the header's declarations. Two more
  pairs, each in both orders, are a lane's records (#4686, #4687): `config.h`
  stringifies and pastes names (the kernel's `IS_ENABLED`), undefines one and
  tests `unix`, recorded in `config-a.c`, where none is a macro and `unix` is
  undefined, and read in `config-b.c`, where all are; and `made-b.c` pastes and
  stringifies `__LINE__` after `made-a.c` left long numbers in the front's
  scratch. (The larger unit of each pair is compiled first whatever the order.)
  Seven more carry transparent unions (#4243): three share `transparent.h`,
  whose union's mark must reach each unit the header is replayed into, and four
  share `transparent-late.h`, whose union the third marks by a typedef after the
  header. The fourth replays the snapshot the third left, so the mark comes back
  off only where it noted the type mutated.
  With and without `-w`, each object must be the path's and the unit's alone.
- **Target features.** Twelve units by the driver, each for its `-march`
  (`tape_test_target_features`): 32- and 64-byte vectors with and without
  the features their instructions need, a function whose `target("avx2")`
  allows its vector, a call from it to one without AVX (the convention's
  error), an always_inline callee or a flatten caller's callee whose target
  is past its caller's and one that isn't, and a target string clang ignores
  with and without `-w`. A unit the features allow is the path's object; one
  they don't names its reason in the path's log and isn't.
- **`-fno-builtin`** (#4251, `tape_test_no_builtin`). Thirty-three units by the
  driver, plain and with `-fno-builtin` or `-fno-builtin-NAME`: `abs` of an
  unsigned value (`-Wabsolute-value`), a library `printf`'s `double` for
  `%d` (`-Wformat`), `abs`'s unused value (a const builtin's
  `-Wunused-value`) and `exit` at a non-void function's end (`-Wreturn-type`
  once it isn't the noreturn builtin), each as clang 23 takes it: the unit
  leaves for the reason where clang warns and is the path's object where it
  doesn't. Three run their `__has_builtin` answers of `abs`, `strlen` and
  `__builtin_abs`. A plain name under the options is an ordinary call:
  `fabs` is not inlined, a constant-size `memcpy` or a literal's `strlen`
  stays a call, and a `memset` of size 0 draws no warning (the fortify and
  zero-size checks ask the library-builtin marks, as `-Wabsolute-value`
  does; the `sizeof`-pointer check clang gives by the name under the
  options too, measured, so it still leaves). An explicit `__builtin_X` stays a builtin
  under them, as clang's does: `__builtin_memcpy` of a constant size is
  the path's object under them (its call of `memcpy`), while
  `__builtin_abs` of an unsigned value and
  `__builtin_printf`'s `double` for `%d` still leave for their warnings;
  `__builtin_expect` runs under `-fno-builtin`.
- **Refusals.** 734 units the path must leave (a syntax error, an
  undeclared name, an `#error`, an unterminated comment or conditional, a
  missing include, a `_Pragma` that pops a macro's definition, a `_Complex`
  type and others): it answers 1, names a reason, and no object exists
  afterwards. It answers so, for the same reason, at its own windows and at
  windows of one token, on one thread and with the front on a thread of its
  own (#3820): where a window ends may not decide what the path takes. Two
  units are an attribute a type doesn't take in a type name longer than a
  small unit's window (512 tokens), among its specifiers and in its
  declarator: the check that read the type name's tokens again from the
  window missed both at the path's windows, and three more refusals at
  windows of one token. Five are labels' addresses it doesn't take: outside a function,
  of a label the function doesn't define, a difference of two in a static
  initializer, a computed goto of an integer, and one in a function that
  takes no label's address (clang's error). Nine are inline assembly (#4247): a
  template the assembler refuses (`outb`), an x87 operand of any register
  (`f`), a call of a symbol and a label the object would name (no symbol is
  placed), a register variable of `ah`, an asm goto out of a cleanup's scope, into one, past a cleanup begun
  after it, and back to a label in one. Three are aliases clang has an error for: of a name the
  unit only declares, a definition that is also one, and one by the C name
  of a function whose symbol has another. Two are `typeof` of an expression
  and of a type name that isn't a typedef's; one is `__auto_type`. Six are a `mode` or `vector_size` attribute on an
  `__auto_type` (#4866): on its declarator, among its specifiers, at file scope, in a statement expression, a mode
  before a vector and a vector among its specifiers, clang's errors; and two more are a mode and a vector_size on a
  statement expression's `int` declarators, whose reader dropped them (clang's 2049, the path's 4305). Six are
  array sizes whose `sizeof` of a pointer's sum the folder passed over unread (#4866, `tape_cc_simple_object_sum`):
  a pointer to an incomplete struct, in a block and at file scope, a pointer, a floating constant, a record and an
  undeclared name added to one, clang's errors; the folder now takes an integer literal or a named integer after a
  complete object's pointer and leaves the rest to the engine, and a program runs the sums it takes and a comma
  (`sizeof(p + 1, 1)`, `int`'s size) the engine reads. Three are
  `__builtin_isnan`'s: of an integer and of two arguments (clang's errors),
  and `__builtin_isnanf`, a name clang doesn't have. One is a volatile
  record's value discarded (#4196), which clang reads by copying it, as the
  path doesn't. Eight are the NaN
  builtins' payloads clang doesn't fold, whose call of `nan` the paths behind
  make (#4209): a pointer that isn't a string literal (a parameter, a literal
  plus an offset), a null pointer constant, and strings `getAsInteger` refuses
  (`"0x"`, `"08"`, `"0O17"`, one with a NUL, `"1.5"` in a static initializer).
  (An `__int128` converted to `float`, which the full pipeline rounds once,
  #4208, was one until #4246 folded it with one rounding too: a program now.)
  Thirteen
  are `long double`'s: a constant past the type's largest value and one that
  rounds to zero (clang's warnings); a record that is a `long double` and
  nothing else as a function's result, defined or called (the ABI returns it
  on the x87 stack); records whose classes the path doesn't decide (a union
  with a `float`, one whose integers and doubles share bytes, so that the
  ABI's merge depends on the members' order, one with integers in its second
  eightbyte alone, one with a member that is memory's, a record around such
  a union) as an argument, a parameter and `va_arg`'s type; and a
  conditional whose second arm alone was a `long double` (#4252 takes it). Five are
  transparent unions whose convention the path doesn't have: the attribute
  on a union's definition, before its body and after it (said there, every
  use of the union by value passes as its first member: a struct of two
  floats in a vector register, where the union's own classes take a general
  one); a typedef whose first member, or whose second, isn't a pointer (the
  typedef's name is the first member's type to the path, which is the
  union's convention only where every member is a pointer); and a typedef
  of a union with a tag. Three are a record aligned past 16 bytes as an
  argument, a parameter and `va_arg`'s type: its place among the stack's
  arguments is at a multiple of its alignment, from a stack pointer the
  caller aligned for it. (Twelve faults planted in those checks each fail a
  case; [the cross-check](#against-the-checkers-programs) found the
  shapes.) Nine are records of 16 bytes with a `__float128` in them
  (#4096), SSE and SSEUP to the ABI, which clang passes and returns in
  vector registers, and which the path, without SSEUP, made memory's (a
  caller read zeros, a callee crashed): a record of one as an argument, a
  parameter, a function's result, a call's and `va_arg`'s type, a record of
  an array of one and one around such a record as arguments, and unions of
  one with a `long` (INTEGER, SSE) and with two `double`s (SSE, SSE). With
  the rule taken out all nine fail; such records only copied stay on the
  path (a program). Five are the edges of type names that define and of scalars'
  compound literals: a designator in a scalar's (clang's error), a second
  element (clang's warning), a storage class after a record defined in a
  type name, a record defined in a parameter's type, and one defined after a
  qualifier (the defining reader is taken where the type name starts with
  the record's or the enum's keyword). (Fifteen faults planted in that code:
  fourteen fail a case, and the other only goes around the one-specifier
  shortcut.) Two are what a skipped group's scan once missed where a block
  of its 64 bytes ends: a `/` before a line splice and a `*` (a comment's
  opening, with an `#else` inside the comment that would be read), and an `R`
  before a quote (a raw string's start; the tests compile with raw strings
  on, as GNU C does). Five are where the RAD Debugger's features stop: a
  `vector_size` on a member, an asm statement that moves to another section, a packed
  bit-field across more than eight bytes, a compound literal in a static
  object's initializer, and a `for` inside a statement expression. Seven
  are warnings that `-w` turns off, compiled without it, as no other
  refusal is: a statement's value without an effect, a comma's left operand
  without one, an object compared with itself, a modifiable static object
  in a C99 inline definition and three packed members' addresses. Each must
  leave, and the same unit must compile when `-w` is given. Two are pointers
  to vectors of other elements and of another size, which is clang's error
  and stays one under `-w`. Five are a table's entries of one token that a
  bit-field doesn't hold: an `int` constant, a suffixed one and an enumerator
  past an unsigned field's width, a constant that takes a signed field's sign
  bit, and a one in a signed field of one bit. Each unit also has the largest
  value its field does hold, which must not be what leaves it. Two are what
  the entry's shortcuts must not hide: an unsigned constant past a field's
  width after a negated entry (the shape of the entry before would pass it
  as one unary `-` made), and `0 && &x` in a `_Bool`'s field, a constant
  the field's width holds that an address's truth made. Three are a
  function-like macro defined again with another body, one used with an
  argument too few, and an unused one whose `#` stringifies no parameter,
  which is clang's error where it is defined. Eighteen are #4205, #4206 and
  #4207's: an `__int128` and a `long` given a pointer by `+=` and `-=`, and
  `&` of a pointer and an `__int128` (clang's errors); a constant
  conditional assigned, incremented, its address taken and its record's
  member assigned (it is no object), and one of an `int` and a record
  (clang's incompatible operand types); an increment and a call of a
  function that is neither const nor pure in `__builtin_assume`'s operand,
  compiled without `-w` (`-Wassume`; the program above has them under `-w`),
  and a volatile object compared in place and a volatile member read there,
  `__builtin_assume`'s name in parentheses (the full pipeline's refusal),
  and an increment, an assignment and a call in `__builtin_expect`'s second
  argument, and a volatile object discarded and added in place there (#4196's
  reads, which clang makes where it doesn't fold the first argument).
  Seven are atomic builtins on
  qualified objects (#4214): a store through a pointer to a `const`, to a
  `const volatile` and to a pointer `const` itself, a fetch-or and a
  compare-exchange of a `const` object (clang's errors), and a
  compare-exchange whose expected object is `const` or `volatile` (clang's
  `-Wincompatible-pointer-types-discards-qualifiers`, which the path leaves
  with `-w` too); a `volatile` object's stores and loads stay the path's.
  Four are `__builtin_offsetof`'s designators clang refuses (#4215): none at
  all, and a subscript of a scalar member, of a pointer member and of an
  array's scalar element. Four are a pointer compared with an integer that is
  no null pointer constant on its right (#4216): a variable with `==`, an
  `int` parameter with `!=`, a variable with `<` and a constant past 32 bits,
  each compiled without `-w` and the path's under it. Clang 23.1 and
  `--no-tape` give each unit the same verdict.

- **`-g`** (`c_tape_debug_test.c`). Every program above is compiled with
  `-g` too (the path's second unit, `c_tape_compile_g`): its object must be
  the plain one with debug sections added (every section of the plain object
  under its name with the same bytes, each relocation by what it names, the
  symbols in their order, and nothing new but `.debug_*` sections and their
  symbols), the same bytes at the three small window sizes, and run to the
  frozen result. Its debug sections are read by the test's own reader, which
  takes nothing on trust: every abbreviation, form and attribute is one the
  path writes, every type reference is the offset of a type's entry, the
  entries nest and end with the unit, each function's range, name and linkage
  are its symbol's, a block or a label is inside what is around it, a member
  inside its record, a record's other children are the types without a tag
  that the members before them name, a declared name is written on the line
  its entry gives, and the line program lists a file once, its rows rise,
  have a token on their line, give each function a row at its start and one
  where its body starts, and end where `.text` does (or where the bodies
  without debug information begin).
- **Probes.** Six programs (`c_tape_debug_test_cases.inc`) take the address
  of the test's probe as `run`'s argument and call it from lines they mark.
  The test is then a debugger stopped there: from the return address and the
  frame pointer alone it finds the line (which must be the marked one), the
  function, the blocks around the address and the objects they declare,
  reads each from the frame or from its address as its type's entry says
  (numbers, enumerators by name, bit-fields, records, arrays, strings,
  pointers followed once), and walks out through the callers' frames. A
  local in a callee-saved register (a home, #3820: `DW_OP_reg3`, `reg12` to
  `reg15`) is read where the register's value is: the probe's entry saves
  rbx and r12 to r15 as the marked line left them, and each frame's prologue
  pushes, read from its function's code, say where the frames below it saved
  the caller's values. What
  it reads, with each function's rows' lines, is compared with a frozen
  text: scopes and shadowing; types; parameters in registers, on the stack,
  by value in memory, a variable list and a function's static object; lines
  (a call over two lines, a macro's lines, a loop's parts, a switch, a
  label, `#line` with a file's name); `long double` (a parameter on the
  stack, a local, a record's member, the unit's own); and nested types (the
  records and enums a member's declaration defines without a tag, each inside
  its record's entry after that member's, through a pointer, an array, a
  qualifier and a function's result; one asked for before its record; an enum
  no member has; a type only a cast names, and not one a cast in `sizeof`'s
  operand names; `__uint128_t`; a declaration's later declarators after an
  initializer's or a bit-field's width's type name; a `typeof` of an
  expression; an enum that only a static table's entries name, which is
  written as an enumerator named in code makes its enum written). That last
  program's text has the unit's typedefs, records and
  enums too, a line each and a child under its parent. Each text was checked
  against gdb's reading of the same object linked into a program (break in
  the probe, `up`, `info args`, `info locals`, `bt`, `ptype`). To freeze one
  again after a change to what a line's code is,
  `BUSTER_TEST_TAPE_DEBUG_PRINT=1 ./build/compiler test-tape` prints every
  program's reading.
- **`--cross-check`** has `llvm-dwarfdump --verify` read each of those
  objects too: no error, and nothing it warns of.
  It also links the runtime inputs under `tests/tape/linked/` with Clang.
  Weak function addresses (#4300) are checked with no definition, an object
  definition and a shared-library definition, both with PIC and without;
  conditionals, loops, logical operators and pointer controls must all use
  the address resolved by the linker. Objects whose flexible array members
  their initializers give elements (#4699) are built by the path into a
  PIC library that a non-PIC executable copies them from: each symbol's
  size is clang's, the type's size or the last element's end, the larger
  (also for statics, constants, thread-local objects and named sections),
  so the copy relocation copies the elements too. The variadic record inputs (#4303)
  cross tape and Clang `-O0`/`-O2` caller/callee objects. Their INTEGER, SSE
  and mixed records exercise available and exhausted register classes,
  16-byte stack alignment, an empty tail-padding eightbyte and the scalar
  argument after each record. The aligned typedef inputs (#4329) pass,
  return and share as globals records whose members' types are typedefs
  aligned below their types: off the original alignment (memory) and at it
  (registers), with scalars, a `double` and a record viewed, and a vector's
  record shared as a global (one holding a vector isn't passed by value). The
  `__int128` inputs (#4246) pass 128-bit integers in register pairs, on the
  stack after a single register left and after an odd stack slot, through
  `...` and `va_arg` with registers left and exhausted, through function
  pointers both ways, and return them; the callee's `operate` divides,
  shifts by counts known at run time and converts to and from the floating
  types around values held in registers, its results frozen from clang -O0,
  -O2 `-fwrapv` and its undefined-behaviour sanitizer. Planted faults (a
  parameter's or an argument's stack alignment, the register left consumed,
  a result's or a return's halves swapped) each failed a mixed pair. The
  `__float128` inputs pass it in the eight vector registers, on the stack
  past them and after an odd stack slot, through `...` and `va_arg` from the
  save area and the overflow area after an odd number of slots, and through
  function pointers both ways; the callee's `operate` runs every operator,
  comparison (a NaN's among them) and conversion, static initializers and
  `++`/`--` through pointers. Planted faults (a parameter's, an argument's and
  `va_arg`'s stack alignment, the parameters' registers swapped, the save
  area's end, a result read from xmm1) each failed a mixed pair. The
  record-class inputs (#4694, #4695, #4698) pass and return records as clang
  classes them: an empty record (`struct {}`, `int z[0]`) or one of unnamed
  bit-fields alone carries nothing (no register, no stack, no result's
  address), also beside an ordinary member; one whose first eightbyte is
  only unnamed bit-fields or padding passes its second alone in its class's
  next register, also past the registers; and a record with a flexible array
  member (a union's, or a struct ending with such a struct) is memory's.
  `va_arg` of one whose first eightbyte has no class fetches the second alone from its class's save area, at its
  offset in a temporary, as clang 23 does (#4252, part 16: `c_builtin_varargs_lower_test.c`'s `CBuiltinVaTestHigh`, in
  `main_unit_backend.c`); a record of no class at all leaves.
  The packed-record inputs (#4696, #4697) lay out packed and `#pragma pack(1)`
  records with zero-width bit-fields, which round the next member up to
  their type's alignment there too, and pass and return records that hold
  a packed or `#pragma pack(2)` record: memory's where one of its members
  lands off its type's alignment counted from the outermost record (a packed
  `int` at 1, 2 or 6, a packed `double` at 3 or 4, an array's second
  element), registers where all land at theirs. A matching mistake in both tape objects therefore cannot conceal an ABI
  disagreement.

Twenty-two faults planted in the debug information's writer, one at a time,
each fail the test, and twenty-seven more in what the RAD Debugger's
converter's check added to it ([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-debug-3743-2026-11-30)
lists them with what caught each).

Under MemorySanitizer the called program's result is unpoisoned: the generated
code is not instrumented; and what the probes read of its frames is copied by
code no sanitizer instruments.

### Against the checker's programs

`test-tape`'s programs are the path's own. The checker's are a second set it
was not written against: each unit of `tests/checker/programs` that defines
`tested()` is run by `test-checker` against clang's build of the same source,
both linked with a harness of clang's that holds the functions the programs
call and that calls theirs (`check_test_program_harness`, in
`c_check_program_test.c`). The record's `xcheck.sh` does the same with the
path's object in the checked one's place: the harness's text is taken from
that file, the oracle is the unit with each global the object defines
renamed `oracle_NAME`, and the harness's status says whether `tested()` and
`oracle_tested()` agree on its inputs. It is a script of the record, not a
row of CI: run it after a change to a convention (how an argument, a
parameter, a result or `va_arg` travels) or to what the path takes, with
the product (`PRODUCT=1`) and with the record's harness in both of its
modes, and compile the RAD Debugger's units again (the record's
`radunits.sh`): a rule that leaves a shape can take a unit that has it. Two
of its lines are known: a unit whose expected result is not
clang's by the test's own account (a result's temporary aligned as buster's
contract says, `hidden-result-direct-temporary-alignment.c`), and, with the
record's harness alone, a unit that asks `__has_attribute(overloadable)`,
which the product answers as the full pipeline does.

### Lua's test suite

Lua 5.4.8's own tests (`lua-5.4.8-tests`, not in this repository) run an
interpreter the path built through far more of it than the comparison's
scripts do. The record's `luafull.sh NAME COMPILER...` builds Lua with the
suite's `ltests.c`, `LUA_USER_H="ltests.h"` and readline, and the suite's five
C libraries, each unit by `COMPILER... -c`, and runs `all.lua` in its complete
mode in a copy of the suite; it says which path wrote each object. Run it
with `build/compiler --tape` and with clang after a change to the generator's
values, branches or calls: the complete mode turns every `lua_assert` on,
which is glibc's `assert` inside expressions, and found the statement
expression's branch that `test-tape`'s case is for. Give it a pipe for
standard input (the script does): `files.lua` expects a seek on it to fail.
The record's `sqdebug.sh` is the same kind of run on SQLite: `sqlite3.c` and
its shell by `-c --tape` with `EXTRA=-DSQLITE_DEBUG` (SQLite's assertions,
`ALWAYS` and `NEVER` among them, which put an `assert` in a conditional's
arm), and the repository's `tests/sqlite` scripts by that shell against
clang's build of the same.

### Random functions against clang

The record's `exrun.sh SEED COUNT COMPILER` writes `COUNT` functions with
`exgen.py` (or `GEN=exgen2.py`, which adds bit-fields, a union, 128-bit
integers, `long double`, records copied, function pointers, builtins and
gotos; `exgen3.py`, records of every class of the ABI by value; `exgen4.py`,
expressions under register pressure), builds them by clang with `-fwrapv` at `-O0`, at `-O2`
and under its sanitizers, and by `COMPILER -c --tape -fwrapv`, and runs each
function in a process of its own over eight inputs. A function on which
clang's three builds disagree is set aside (the generator's own fault); the
object must be the tape path's, or the script prints what the path left the
unit for, which is how the generator is kept inside what the path takes.
Nothing in a function depends on the order its operands are evaluated in.
Run a few seeds after a change to the generator's values, registers or
calls: its second form found the evictions `test-tape`'s case is for on its
first seed, after every other check had passed.

## Legacy SSE and the upper vector state (#5118)

The path writes AVX-512 code that leaves the upper halves of ymm0 to ymm15
dirty, and nothing before a later SSE instruction clears them. On Sapphire,
Emerald and Granite Rapids each legacy (non-VEX) SSE instruction then costs
about 100 cycles: 37 ns against 0.16 ns on an Emerald Rapids VM, even a
register move. So where the function's target has AVX (`function_features`,
which honours a `target` attribute), the path's 16-byte moves are VEX's
`vmovdqu`, not `movdqu`: `tape_cc_move16`, through `tape_x_head`'s
`BUSTER_TAPE_X_VEX`. That covers a record's copy (`tape_cc_copy_record`) and a
16-byte vector's move (`tape_v_move`). Without AVX the encoding stays legacy.

With CI's flags, the self-host's stage 2 smoke (`selfhost.yml`, 14 commands)
on that VM went from 703.8 s to 119.0 s: test-lexer 302.6 to 43.4 s and
test-baked-tables 89.3 to 9.4 s. `test-tape`'s `tape_test_vex_moves` counts
both encodings in a copy and a move compiled for `x86-64` and `x86-64-v3`, and
in a `target("avx")` function.

Other legacy SSE the path writes isn't converted: `tape_v_encoding`'s other
16-byte operations, and scalar floating code (`movsd`, `addsd`, conversions).
None of it was hot in the self-host's profiles.
[The measurements](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/selfhost-intel-legacy-sse-2026-12-14).

## Measuring

Timings come from the 9700X under the lock, from a Release build, as
[the shared rules](../../AGENTS.md#sharing-the-9700x) say.
`./build/compiler -c --tape --time-stages ...` prints the stages: the front's
work happens inside the generator's pulls, so preprocessing and code
generation are one stage there. The record's harness
(`tape_main.c`, in [the measurement
record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-path-3743-2026-11-29))
calls the entry in a loop with hardware counters and splits a profile between
the front (`front_*`) and the generator (`tape_cc_*`, `tape_x_*`).

## The gates (#3818)

[#3817](https://github.com/buster14a/buster/issues/3817) makes the tape path the only C path, a step at a time. Its
step 0 holds the path where it stands while it gets there:

```sh
C=build/corpus    # tools/ci/fetch-corpus.sh's
H=(--predefines $C/provenance/gnu17-pinned-predefines.txt --target=x86_64-linux-gnu -march=znver5 -std=gnu17 -nostdinc
   -isystem $C/headers/usr/lib/clang/23/include -isystem $C/headers/usr/local/include -isystem $C/headers/usr/include)
./build/compiler test-tape --differential --tape-ceiling 0 --tape-floor 946 --list verdicts.txt tests -- "${H[@]}"
```

- **The differential** (`c_paths_differential.c`) compiles every C file
  under the directories with a plain `-c` and with `--no-tape -c`, in pooled worker processes, with the options after
  `--` on both: the frozen corpus's pinned predefines and headers, so that its counts are every host's. A file
  differs where the two exit otherwise or print other bytes. The tape path writes a unit where its run exits 0 and its
  bail log (`BUSTER_TEST_TAPE_BAILS`) names nothing. `--tape-ceiling` is the most files that may differ and
  `--tape-floor` the fewest it must write printing what the full pipeline prints; `--list` writes each file's verdict
  (`differs`, `writes` or `leaves`), so that two runs' lists say which units a change took or lost.
  The correctness inventory's row ("Compare the tape path with the full pipeline on tests/'s and c-testsuite's C
  files") holds `tests/` at 0 and 953 (713 until #4352's unit, which joins the tests/ tree, took 1; 567 until #3817's cleanup attribute and late builtins took 33, 600 until #4248's
  pragmas and the fixtures merged meanwhile took 39, 639 until #4248's pack, eval_method, `__builtin_constant_p` and
  weak alias forms took 12, 651 before #4403's two said units, 653 until #4383, whose catalog's silent library
  declarations it took with the units written since, 673 until the units written since then took 33, 706 until #4351's
  attribute units, 709 after them, 711 with #4377's atomic-alignment units `void-pointer-cast.c` and
  `cas16-aligned-list.c`, in 5,715 files, and 713 with #4345's two, its `tests/tape/pretty-function/signatures.c`
  among them, 725 with 11 of #4293's writing fortify fixtures, 727 when #4244's array sizes read by the expression's
  engine took one and its fixture `tests/tape/type-constants/engine.c` one, 741 when its variable length arrays took
  13 and their fixture `tests/tape/variable-length-arrays/scopes.c` one, 783 when #4249's `typeof` and
  `__auto_type` took the rest, 36 of the units its inventory counted and its 4 `tests/tape/typeof/` fixtures among them,
  and 953 now, #4253's clear_padding and addressof taking 6 beside #4247's asm goto within a cleanup's scope taking 3 (`tests/checker/cleanup/0064.c`, `0065.c` and its fixture `tests/tape/inline-assembly/cleanup-goto.c`) (932 until #4244's specifier constants took 8 constant-expression units and its fixture `tests/tape/type-constants/specifiers.c`, the type-name VLAs of #4244 took 2 and #4622's nullability fixture `tests/tape/typeof/nullability.c` 1; with the batch merged after it at 932: #4572's inline assembly, #4567's builtins, #4583's options and #4250's `-W` options stack, whose 47 `tests/tape/wall/` and `tests/tape/extra/` units say nothing without -Wall or -Wextra) and c-testsuite's programs at 0 and 198 (197 until #4244's variable length arrays took `00207.c`): since step 1's checks
  and 953 now (947 until #4253's clear_padding and addressof took 6; 932 until #4244's specifier constants took 8 constant-expression units and its fixture `tests/tape/type-constants/specifiers.c`, the type-name VLAs of #4244 took 2 and #4622's nullability fixture `tests/tape/typeof/nullability.c` 1; with the batch merged after it: #4572's inline assembly, #4567's builtins, #4583's options and #4250's `-W` options stack, whose 47 `tests/tape/wall/` and `tests/tape/extra/` units say nothing without -Wall or -Wextra) and c-testsuite's programs at 0 and 198 (197 until #4244's variable length arrays took `00207.c`): since step 1's checks
  (#3820) no file
  differs, there or in musl's, Lua's and SQLite's units. A change of the path may raise the floor (the run prints the
  value it could take), never lower it, and the ceiling stays 0: a unit the path writes must print what the full
  pipeline prints, and one it can't tell yet leaves to the full pipeline. A change that makes the path leave
  silent units on purpose, a check that is wider than the full pipeline's, lowers the floor by them and says so. So
  does a fix of the full pipeline that makes a unit the path wrote silently print something: c-testsuite's floor was
  198 until #4383, whose `00025.c` declares `int strlen(char *);`, clang's `-Wincompatible-library-redeclaration`,
  which the full pipeline now prints and the path leaves to it (as it does `tests/`'s
  `driver/warnings/call-warnings/0014.c`, whose catalog row turns that warning off).
  Each file is compiled a third time by `--tape-pipe -c` (#3743), which must be the default compile: the same exit,
  output and bail log, and, where the tape path wrote the object, the same bytes (two objects whose `__TIME__` or
  `__DATE__` read another second aren't compared, and the line counts them). Each piped compile's log
  (`BUSTER_TEST_TAPE_PIPED`) says whether it piped; the run's line counts the written objects that did, and the
  row requires every one (`the same object for N of the tape path's N, N of those piped`), less the K objects the
  clock left uncompared, which its check (`tape_pipe_held`) allows: `the same object for N-K of the tape path's N
  (K not compared: ...), N-K of those piped` (it failed a run on 2026-12-14). `--list` gives the
  piped run's verdict too: `differs`, `piped`, `unpiped` or `clocked`. The row's negative case runs first, on three
  stand-in files with `BUSTER_TEST_PIPE_FAULT=BUSTER_PIPE_FAULT`: one whose piped object gains a variable, one whose
  piped compile prints a `#warning` (and leaves the path), each named on a `DIFF` line, and the run fails. The
  third run costs what the default one does: on a 4-CPU container, `tests/` went from 5.3 s to 9.0 s (12.4 to 20.2
  s of system time) and c-testsuite's programs from 0.2 to 0.3 s.
- **-S's text** (`test-tape --assembly`, #3817's step 2, `c_paths_differential.c` and `c_tape_assembly_test.c`)
  compiles the same files with a plain `-c` and with `-S`, both by default, and, where the path writes the `-c`
  object, assembles the `-S` text with clang (`--assembler PATH`) in the worker: its object must be the `-c` one
  (sections' bytes, relocations and symbols: [the driver's guide](driver.md#-s-on-the-tape-path-3817)).
  `--tape-ceiling` is the most whose text isn't their object, `--tape-floor` the fewest that hold, and
  `--leave-ceiling` the most that `-S` leaves to the full pipeline though `-c` writes them; `--list` writes each
  file's verdict (`holds`, `differs`, `-S leaves`, `leaves`). The correctness inventory's row ("Hold the tape
  path's -S text to its -c object") holds `tests/` at 0, 950 and 3 (932 until #4244's specifier constants; 782 until the batch after #4249, #4572's inline assembly, #4567's builtins, #4583's options and #4250's `-W` options stack, whose 47 `tests/tape/wall/` and `tests/tape/extra/` units say nothing without -Wall or -Wextra; 740 until #4249's `typeof` and `__auto_type`, 705 until #4351's attribute units, 708 after them, 710 until #4345's two, 724 until #4244's array sizes, 726 until its variable length arrays; 941 with #4622's nullability fixture, 942 with #4244's type-name VLAs; 944 with #4247's asm goto within a cleanup's scope, 950 with #4253's six; an inline definition beside an external
  reference of its own name, `tests/driver/programs/inline-modes/direct-source.c`'s and since #4252
  `tests/tape/selfhost/elsewhere.c`'s, which took the third: two symbols of one name, which an assembler can't make,
  and since #4252
  `tests/driver/hex_escape_recovery/valid.c`'s section named `literal\x`, which GNU as reads as an escape and clang
  as it is: `c_tape_assembly.c` leaves such a name; 944 with #4247's asm goto within a cleanup's scope, the same
  three units as -c's), c-testsuite's programs at 0
  and 198 (with `-g --tape` too; 198 until #4383's `00025.c` left, as above, 197 until #4244's `00207.c`), musl's
  `src/` at 0 and 1,398 with its build's options (1,378 until #4572's inline assembly; 1,372 until #4244's variable length arrays took six; 1,153 silent
  units and the 219 whose `-S` says what their `-c` says, #4403), and SQLite's
  two files at 0 and 1 (`shell.c` left the path until #4252 held const reads' folds to clang's) with the differential's. Lua 5.4.8's 34 files hold too (with `-g --tape` as well), out of the inventory: the
  frozen corpus doesn't have them.

  ```sh
  ./build/compiler test-tape --assembly --tape-ceiling 0 --tape-floor 512 --leave-ceiling 1 --list texts.txt tests -- "${H[@]}"
  ```
- **The count before the merge** ([the CI guide](ci.md#the-compiles-count-before-the-merge)): the hosted row's
  instrumented count of `-c sqlite3.c`, the tape path's since #3820, judged against the change's base; a change that
  moves it states its move in a file of its own in `tools/ci/compile-count/` (`tools/ci/compile-count/tape/` holds
  the statements of the tape path's own count before #3820). #3817 holds a step's stated moves to zero or less.
- **The 9700X's count after the merge**: "Hold sqlite3.c's compile to its instructions' baseline" holds the default
  compile's user instructions, the tape path's, to `tools/ci/compile-instructions.txt`.

## Builtins and attributes (#3817)

#3817's list 1 counts the units the path leaves to the full pipeline. Its two largest families were a builtin's name
the path hasn't bound and an attribute it doesn't know ([the recount by name](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-builtins-attributes-3817-2026-12-05)).
Each one the path takes keeps clang's semantics and diagnostics. Where the path can't tell what clang would say, the
unit leaves.

**The cleanup attribute** (`c_tape_cleanup.c`): a block's automatic variable with `__attribute__((cleanup(f)))`. `f`
is bound when the attribute is read, and the variable joins a table of the unit's, made at its first cleanup. The
calls `f(&variable)` are made innermost first wherever the scope is left: its block's closing brace, a break or a
continue, and a return, whose GP or float result waits in a slot across them. The statement loop's one test of
`.text`'s room stands for "a cleanup is in scope" too (`statement_limit` is 0 then), so a unit without one pays
nothing more. These leave: a goto or a label in a cleanup's scope, a case label past one, a for statement's first
clause, a statement expression's variable, a return of a record, a vector, a `long double` or an `__int128` past one,
two cleanups on one declaration, one on anything but a block's automatic variable (`-Wignored-attributes`), and a
function whose parameter doesn't take the variable's address. A cleanup's variable is never a home (#3820): the call
takes its address, so it keeps its slot of the frame even where the census chose its name. The typed stream's sink
(#4191) refuses a function with a cleanup, a builtin bound late or a library builtin, which the lowering keeps.

**The builtins bound late** (`c_tape_builtins.c`). They have no entry in `tape_builtin_names` and are not interned at
init, which would cost every unit its pages. A name with no binding already reaches a rare branch,
`tape_cc_operand_ident_slow`'s `TAPE_VALUE_NONE`. There `tape_cc_builtin_late` asks `cbuiltin_resolve`
(`c_builtin_catalog.c`, the full pipeline's catalog) and binds a taken builtin as `TAPE_BUILTIN_LATE` plus its
catalog number. A plain compile without one runs none of it:

- **Classification**: `__builtin_isinf`, `isfinite`, `isnormal`, `issubnormal`, `iszero`, `issignaling`, `signbit`,
  `signbitf`, `signbitl`, `isinf_sign`, `isfpclass`, `fpclassify`, `fabs`, `fabsf` and `canonicalize`, `canonicalizef`
  and `canonicalizel`. A float's or a double's bits make one class number (zero, subnormal, normal, infinity,
  signalling and quiet NaN, plus 6 if negative) by a carry chain of five compares, and a predicate's result is one `bt`
  against its table of classes (`isinf_sign` subtracts two; `fabs` clears the sign; `isfpclass`'s table is its mask's bits
  on those numbers, a NaN's bit either sign). A long double's (#4252, the
  bootstrap's `c_builtin_float_lower_test.c`) are the x87's encodings, which clang tells apart: six bits of its fields
  (the fraction below the integer bit nonzero, the top fraction bit, the integer bit, the sign, a zero and an all-ones
  exponent; `tape_cc_x87_index`) index tables of 64 answers, one `bt` and `adc` for each bit of the answer
  (`tape_cc_class_select`); a constant's answer is folded. The answers are clang's for each encoding, from
  `c_builtin_float_classes.c`, the full pipeline's own (`cbuiltin_float_class_table`): the x87's compares (isnan,
  fpclassify and the masks one compare tests) take an unsupported encoding as unordered and a pseudo-denormal as a
  number, the integer tests the rest, and under `FENV_ACCESS` or strict exceptions (strictfp code) the integer tests
  alone, by which isnan counts a pseudo-denormal too. `fpclassify`'s five selectors must be integer constant
  expressions, as must `isfpclass`'s mask (0 to 1023), both by the call's scan (`tape_cc_ice_scan`): clang evaluates
  only the selected selector, and a mask that isn't one is its error. `canonicalize` is `x * 1.0`, `mulsd`, `mulss` or
  `fmulp` as clang's, never folded. `tests/tape/selfhost/float-classes.c` runs every encoding of each sign through each
  of them, plain, under `FENV_ACCESS` and under strict exceptions, with clang -O0's value.
- **Fences**: `__atomic_thread_fence`, `__atomic_signal_fence` and the `__c11_` ones. On x86 only a thread fence
  that is sequentially consistent, or whose order isn't a constant, is code (`mfence`), as clang emits it.
- **Alignment**: `__builtin_align_up`, `align_down` and `is_aligned`, of an integer, an object's pointer or an
  array, in the value's own width and type, as clang's `BuiltinAlignment` does. Clang folds the alignment
  (EvaluateAsInt, side effects allowed) and checks it (at least 1, a power of two, within the value's width; 1 warns).
  The path takes a constant it folded and checks it the same way, or a plain read of an object that isn't const. Any
  other alignment may be one clang folds, so it leaves. A bool's or an enum's value or alignment is clang's error, but
  an enumerator is an int.
- **Overflow**: `__builtin_add_overflow`, `sub` and `mul` over any integers but bool, and the 18 typed ones
  (`__builtin_sadd_overflow` to `__builtin_umulll_overflow`), whose operands are converted to their prototype's with a
  call's checks. The result goes through a pointer to a plain integer (to the typed one's type exactly; a pointer's
  constant too). The exact result is computed against the destination's range in fixed registers, after the values
  leave them as for a call.

- **Library builtins** (#4253): `__builtin_X` of a library function X (`memset`, `memcpy`, `strlen`, `sqrt`,
  `printf`, `abs`, ...) is a call of X, as clang makes it where it doesn't fold the call. `tape_cc_builtin_library`
  reads X's builtin prototype as a declaration of X is checked (`CTapeRequest.library_prototype`, #4383; none under
  `-fno-builtin`), and binds the name to X's symbol: an earlier declaration's, which must be an external function
  with a prototype compatible with it, or else one made with the prototype's type, the builtin's identifier and X's
  name (`TapeObjSym.name`). A `FILE`, `jmp_buf` or `ucontext_t` it names is the file scope's typedef, under any
  block's of the name, as clang's builtin's is. At the call the callee becomes that symbol's (`tape_cc_builtin_library_callee`), so the
  call is X's and so are its checks: the library's format, `-Wfortify-source`, `-Wsizeof-pointer-memaccess`,
  `-Wabsolute-value`, a memset's zero size and a const function's unused value: the library builtin's branch gives them
  X's name, so that a declared function's call runs the checks as it did (the compile's count of `sqlite3.c` didn't
  move). A later declaration of X leaves (two symbols would spell it: `tape_cc_library_builtin_declared`, by the
  declarations' hook). These leave as undeclared names: the returns-twice functions and
  `longjmp` (other builtins: `__builtin_setjmp`'s buffer is five words), and the comparisons (`strcmp`, `strncmp`,
  `memcmp`, `bcmp`, `wcscmp`, `wcsncmp`, `wmemcmp`), which clang folds where it reads both operands, a literal's or a
  const array's, to -1, 0 or 1, where the library's result is any value of its sign. So does a `__builtin_X` clang has
  no spelling of, though X is a library builtin (`__builtin_exit`, `__builtin_isalpha`, `__builtin_strtol`: clang's
  "use of unknown builtin", #4721), which the driver's `__has_builtin` (`C_TAPE_QUERY_HAS_BUILTIN`, clang's answer)
  tells. A declaration with linkage of a name clang knows as a builtin (`int __builtin_popcount(int);`, a definition
  of `__builtin_expect`, `int __builtin_strlen;`) leaves too (`tape_cc_builtin_declared`, its name tested for the
  `__builtin_` spelling first): clang's "conflicting types", "definition of builtin function" or "cannot redeclare
  builtin function" (wider: a prototype clang finds the builtin's). `test-tape`'s
  `tape_test_library_builtins` runs `tests/tape/library-builtins/` by the driver, whose request has the prototypes.

- **Alloca** (#4253): `__builtin_alloca` and its uninitialized and with_align forms make their room below the
  stack pointer (`tape_cc_builtin_alloca`), the size evaluated once and rounded up to 16, the address past the
  outgoing arguments' room (patched at the function's end in the variable arrays' table, `tape_cc_vla_patch`),
  rounded up to an alignment past 16 bytes as clang and the full pipeline round it (the with_align alignment
  is in bits: 512 bits is 64 bytes); freed at the function's exit, so a loop's pile up and a block's stays
  usable past it, as clang -O0's dynamic alloca does. It leaves in a variable length array's scope (whose
  restore would give the room back at the block's end), under `-fstack-clash-protection`, in a musttail call's
  arguments and of an alignment that isn't a power of two constant in [8, 524288] bits; in code that isn't
  kept no room is made. `tests/tape/library-builtins/alloca.c` runs the shapes and `alloca-align.c` the
  alignments.

- **Quiet comparisons** (#4253): `__builtin_isgreater`, `isgreaterequal`, `isless`, `islessequal`,
  `islessgreater` and `isunordered` of two floats or doubles (a float beside a double made a double): `ucomiss` or
  `ucomisd`, whose flags give the condition (above, above or equal, not equal, parity), false for an unordered pair
  but to `isunordered`. Of a long double (#4252, part 16: `c_check_builtin_float.c`'s checker folds; a float or double
  beside one made a long double), both on the x87 stack, the first operand on top (the second for `isless` and
  `islessequal`), `fucomip` (quiet in any floating environment) and the other popped, whose flags are read the same
  way (`tests/tape/machine-builtins/compare-long.c`). An integer's operand, which clang converts and may warn of,
  leaves.
- **The machine's** (#4253): `__builtin_thread_pointer` (`fs:0`'s word), `__builtin_frame_address(0)` and
  `__builtin_return_address(0)` (rbp, and the word above the saved one: every function the path makes keeps rbp as
  its frame's), and `__builtin_debugtrap` (`int3`). The catalog has no row of the thread pointer or the debug trap,
  so they have the path's own numbers past its rows. A caller's frame, a level above 0, leaves: the full pipeline
  doesn't make it ("unsupported"). Clang wants the level as an integer constant expression (#4252: the call's scan,
  `tape_cc_ice_scan`), so a level the path folds to 0 that isn't one, `(0, 0)`, leaves, as does a frame's address
  in a static initializer.
- **Addressof and clear_padding** (#4253): `__builtin_addressof(e)` is `&e` as the operator takes it
  (`tape_cc_builtin_addressof`): its operand's place, not its value, made a pointer to the operand's type as
  written (an array's not decayed), of a dereferenced pointer, a member, a function or a void pointer's
  dereference (which leaves where `-Wvoid-ptr-dereference` may print). A bit-field's, a register variable's, a
  vector element's (marked on the element's value, `BUSTER_TAPE_VALUE_VECTOR_ELEMENT`) and a temporary's leave,
  as clang's errors do; a packed member's is its packed view's address, and leaves for its warning where that
  may print. `__builtin_clear_padding(p)` (`tape_cc_builtin_clear_padding`) zeroes the padding bits of `*p`:
  the intervals its members' scalars, bit-fields and vectors hold are walked from the layouts
  `c_tape_types.c` made (`tape_cc_padding_walk` over `TapeCC.members`), merged, and the complement's runs and
  partial bytes are stored (`and` with the held bits where a byte is part held), an array's elements by their
  element's runs, unrolled or in one loop. Its argument must be a pointer as written to a complete,
  not-const, non-function type with no flexible or variable array in it, and the walk past its room (nesting,
  intervals, stores) leaves: each is clang's error or the full pipeline's, which says it. An array its
  declarator's parentheses spell (`struct S (a)[2]`) the path can't tell from a plain one, its types keeping
  no sugar outside `-g`, and clears where clang leaves its padding: the one shape known to differ.

**What a call is**: a const builtin's unused value is `-Wunused-value` ("ignoring return value of function declared
with const attribute"), in a statement, a comma's left operand or a for's third clause. `tape_builtin_calls` marks
the path's const builtins as pure (the quiet comparisons and the thread pointer too), the new ones and the old (`__builtin_expect`, the infinities and NaNs, the bit
builtins, `__builtin_isnan`), as clang's catalog has them. The fences, the overflow builtins and
`__builtin_clear_padding` have effects. A
builtin's name is bound with an unsupported type, so that `sizeof`, `typeof` or `_Generic` of one that isn't called
(clang's error: "builtin functions must be directly called") leaves; a call's value has its own type.

**weakref and alias** (#4245, `tape_cc_weakref`, `tape_object_weakrefs`). `static int f(int)
__attribute__((weakref("g")));` makes `f` stand for the symbol `g`, the first name a weakref's or an alias's string
gives. Until the unit's end `f` is a weak external name: its uses go through the GOT or the PLT and its address isn't
taken for nonzero. The writer then resolves it by name, as clang's object has it: to the symbol the unit defines as
`g`, local or global; else to an undefined `g` the unit refers to by a declaration of its own, which keeps its global
binding; else to one weak undefined `g` that every weakref of that name shares. A weakref's name gets no symbol of its
own, and a call through it to a static function the unit defines is resolved in place, as an assembler resolves the
`-S` text's call. An alias's declaration, and a weakref's, is never a tentative object, so a static object's alias of
another (`static long b __attribute__((alias("a")));`) is taken. An alias on an object's tentative definition with
external linkage is clang's error and leaves. These leave too, as clang's errors or as what the path doesn't make: a
weakref in a block, without a name, of a name with external linkage, on a definition, beside `weak`, `visibility`,
`used`, a section (any since #4252, and a constructor or a destructor) or an asm label, of a name already used, defined, tentative or thread-local, of an incomplete
object, a declaration of its name after it, a function's weakref of an object or the other way, and any under `-g`.
The C23 spelling `[[gnu::weakref("g")]]` (#4245, `tape_cc_bracket_weakref`) is read where clang applies it as the
GNU spelling is: before a declaration's specifiers, and after its declarator's name before any suffix, one or more
lists of `gnu::weakref` alone whose first named entry is the one (two units in `tests/`: `duplicate-weakref-functions`
and `duplicate-weakref-objects`). It leaves everywhere else clang ignores or refuses it or the path has no place for
it: after a function's parameters or an array suffix (ignored there), between specifiers or before the name, on a
parameter, in a type name, bare without a name in its own lists (a later list's name is clang's error), beside another
scoped name (`gnu::alias`, `maybe_unused`), unscoped or under another scope, with a trailing comma, empty lists, on
a definition (the checks above leave it), and under the typed stream. Every other `[[...]]` leaves.

**musttail** (#4245, `tape_cc_musttail`, `tape_cc_tail_call`). `__attribute__((musttail)) return f(x);` is a jump: the
call's arguments are placed as for the common call (at most six general values), then the homes' registers are
restored, `leave`, and `jmp` to the callee (a pointer's callee first in `r11`), so a recursion of any depth keeps one
frame, as clang's does. An indexed table's callee (`table[i](x)`, #4245) is loaded to `r11` from its base and index
registers before the arguments are loaded, the index having been evaluated before them as the tokens were read; a
statement-expression callee is not loaded so. A function with one keeps every home the census chose (its restores
aren't trimmed). The return's expression must be one call, after any `__extension__` and parentheses around it: a name or a
parenthesized callee, postfix operators, the call. The callee's signature must be the caller's up to qualifiers at any
level (clang's `hasSimilarType`). These leave: another signature, a variadic or unprototyped one, a call in an argument
or anything around the call, a callee the common call doesn't place (records, floats, more than six arguments),
a cleanup in scope, a statement expression, the attribute on a declaration or on a statement but a return, and the
typed stream's sink, which doesn't follow it. The C23 spelling `[[clang::musttail]]` (#4245,
`tape_cc_bracket_musttail`) is taken alone, without arguments, before a return in statement position (after a label
or a case, as a selection's or a loop's body, in a nested block: the two units in `tests/`), with the same checks
and jump. Every other bracket form leaves: repeated in one list or in two, with empty or other arguments, beside a
sibling (`clang::nomerge`), in the `_Clang::__musttail__` and unscoped spellings, on a declaration or on any
statement but a return, and every other `[[...]]`.

**Left listed**, with why:

- `__builtin_setjmp` and `__builtin_longjmp`: every callee-saved register is the frame's, which register homes
  (#3820) change.
- `__builtin_fpclassify` of a selector that isn't an integer constant expression, which clang evaluates only where
  it's selected; `__builtin_isfpclass` of a mask that isn't one (clang's error).
- `__builtin_verbose_trap` (its strings must be constant), `__builtin_expect_with_probability` (clang folds a const
  global's probability), `__builtin_clzg` and `ctzg` (a bit-field's or an enum's promotion), `__builtin_clear_padding`,
  and the classification of a `long double` (the x87 encodings).
- An alignment from a const object's initializer, which the path doesn't keep (`tests/checker/align/0043.c`).
- Cleanup, ten units of `tests/`: a goto or a label in its scope (four), a for statement's first clause (two), a
  record returned past one (two), a statement expression's variable (one), and two cleanups on one declaration (one:
  clang's `-Wignored-attributes`, which the full pipeline doesn't print).

The 30 units `tests/` gained on the branch's base: the cleanup attribute 17, the overflow builtins 6, the alignment
builtins 3, the fences 2, the classification builtins 2. Merged with main (`16319d60`), the floor rose from 567 to 600. c-testsuite's, musl's and the RAD Debugger's units had none of either family (the
recount), and Lua's are all the path's already.

## Constants in types (#4244)

#4243's list 1 has a family of units that left at a type's constant: an array's size, a bit-field's width, an
enumerator's value or an alignment that the folder (`tape_cc_const_fold`, `c_tape_types.c`) doesn't read. The folder
reads a token at a time and is on every array's size and every enumerator, so it stays the fast path. The engine reads
type names, which read specifiers and declarators, so **types never call the engine**: that would be recursion, which
`check-call-graph` refuses. #4249's `typeof` types ahead for the same reason.

- **A declaration's own outermost array size** (`T name[size]` at file scope or in a block: its declarator's first suffix
  at the name's level, not a member's, a parameter's or a type name's) is read after the declarator, by
  `tape_cc_declaration`, which the engine never calls. Where the folder meets what it doesn't read there, it gives its
  reason by `tape_cc_const_unread`; `tape_cc_const_int` takes it back (`tape_cc_const_defer`), passes over the size to
  its `]` with its tokens held (`TapeCC.hold`), and the declarator makes an array marked variable
  (`BUSTER_TAPE_MARK_VARIABLE`), not complete. `tape_cc_const_resolve` (`c_tape_constants.c`) then reads the size by
  the engine in its constant mode (code that isn't kept, as a static assertion's) and makes the array of that size:
  `_Generic`, type names with declarators (`sizeof(int (*)(int))`), joined and wide string literals, a function's size
  and alignment, a floating constant a cast makes an integer.
- **Integer constant expressions:** the engine folds floating arithmetic, which C's integer constants don't have
  (`int a[(int)(1.0 + 2.0)]` is a variable length array to clang): a floating constant leaves unless it is a cast's
  immediate operand, the cast to integer keywords alone, or sizeof's or `_Generic`'s whole operand.
- **Operands a constant condition skips** (#4671): the engine folds `1 || g`, `0 && f()` and `1 ? 2 : g`, whose
  skipped operand names an object or calls a function, but none is an integer constant expression (C11 6.6p3, clang's
  `CheckICE`: an operand that isn't a constant's counts whether it is evaluated or not; inside sizeof it doesn't).
  Where `tape_cc_const_resolve` reads the size (`TapeCC.const_ice`), the engine's three skips (`&&` and `||`'s right
  operand, `?:`'s other arm) check the operand they discard (`tape_cc_const_skipped`, cold, behind a byte that only
  those branches test): one that isn't a constant makes a block's object or typedef a variable length array, as
  clang's is (`long a[1 || g] = { 0 };` then leaves as any initialized one does: the full pipeline refuses it), and
  any other array, which clang folds with `-Wgnu-folding-constant`, leaves the unit (`tape_cc_bail_warning`; under
  `-w` the path folds it as the full pipeline does). The other constant contexts agree with the full pipeline as they
  are: an enumerator's value, a bit-field's width, a member's array and a type name's array are the folder's alone,
  which leaves at the name; a case label and `_Static_assert` fold silently in clang, the full pipeline and the path
  alike (clang says `-Wgnu-folding-constant` there only under `-pedantic` or the option, which send the unit to the
  full pipeline before the path is tried). `tests/tape/folded-sizes/` holds a run case (block arrays made variable
  beside sizes whose skipped operands are constants, and static initializers, which may only fold) and four refusals.
  sqlite3.c's instrumented count (`compile-count.sh`) is the base's to the instruction.
- **Fixed on the way**, each also wrong before in a function's body: `__alignof__` of a function is 4, as clang's (the
  engine gave 1); the folder's `sizeof(L"hi")` counted bytes, not `wchar_t`s (it left the folder then; the folder
  counts its units since, above); a parameter
  list's comma after its `(` or after another comma (`int (*)(int, , int)`) is clang's error, which the path took; and
  `_Generic`'s associations and choice compare a function without a prototype with one as C does (`int (*)()` and
  `int (*)(double)` are compatible, so two such associations are clang's error), while a typedef's redefinition still
  asks for the same type.
- **Constants inside specifiers** (#4244): the folder reads more of them itself, where types still never call the
  engine: a `_Generic` whose controlling type it tracks exactly (a literal's, a cast's, `sizeof`'s, a lone floating
  constant's; an enumerator's leaves, clang giving each enumerator its value's type where the path gives its enum's
  until the body ends), `__builtin_choose_expr` and `__builtin_types_compatible_p` (the engine doesn't read them:
  #4243's `_Generic` row), `sizeof` and `_Alignof` of a function type or name (1 and 4, as the engine gives them) and
  of void (1 and 1), a type name's folded array sizes (`int[1 + 2]`, `int[sizeof(int[3])]`) and function types
  (`int(int)`), joined and wide string literals in `sizeof`, and `offsetof`'s folded index. That is every enumerator's
  value, bit-field's width, attribute's argument and member's array the folder reaches, through the one
  `tape_cc_const_int` they all read by (`tests/tape/type-constants/specifiers.c`, its result clang's at `-O0` and
  `-O2`, and two refusals for the shapes still left).
- **Still left:** the specifier constants above that the folder doesn't track (a `_Generic` of an enumerator or of a
  variable, a cast to a type name more than specifiers, pointers, function types and folded arrays), type names'
  variable length arrays, `__builtin_choose_expr` and `__builtin_types_compatible_p` in expressions (the engine
  doesn't read them there), C23's `[[...]]` attributes after a declarator (#4245), compound literals in constants,
  reads of const objects' initializers (`const int a[2] = {2, 5}; enum { E = a[1] }`), and what variable length
  arrays still leave (below).

`test-tape`'s case "declarations' array sizes the folder leaves to the expression's engine" (`tests/tape/type-constants/engine.c`,
its result clang's at `-O0`, at `-O2 -fwrapv` and under its undefined-behaviour sanitizer) runs them, and five refusals
hold what must still leave.

**Variable length arrays** (`c_tape_vla.c`). A declaration's own outermost size that is no integer constant, in a
block's object or typedef, is evaluated by `tape_cc_const_resolve` right after the declarator, as C evaluates it, into a
slot of the block (still no call from types into the engine):

- The type is an array not complete, marked variable (`BUSTER_TAPE_MARK_VARIABLE`), whose slot holds its size in bytes
  once its element is known: every path that asks for a complete type refuses it as before (arithmetic on a pointer to
  one is "a pointer to an incomplete type"), and `sizeof` of an object or of a typedef's type reads the slot.
- The object is room below the stack pointer (its size rounded to 16), above the frame's outgoing arguments, whose size
  is known at the function's end (each address's `lea` is patched then); its name is the object through a slot holding
  its address (`TAPE_VALUE_IND_SLOT`), as an over-aligned local's is. With `-g` it is described through that slot as an
  array of no bound.
- The stack pointer before a block's first is kept in a slot of the block and given back at the block's `}` and at a
  `break` or `continue` out of it; a return's `leave` gives back everything. Once a function has one, every statement
  to its end goes through `tape_cc_vla_statement` first, as for a cleanup (`TapeCC.statement_limit`): a goto must have
  the same arrays in scope as its label (a serial of the latest array or typedef in scope stands for them all), else
  the unit leaves, and so do a case label in one's scope, labels as values and a computed goto.
- A parameter's outermost `[n]`, `[static n]`, is its pointer's: taken where the size names only objects, constants
  and the parameters before it, with arithmetic (nothing evaluated for its effects).
- A size in a type name is evaluated where the engine reads it, by a frame of its own as `sizeof(int[n])`'s is
  (#4641): `sizeof(int (*)[n])` and `_Alignof(int[n])` read the length in code that isn't kept (clang evaluates
  neither), a cast `(int (*)[n])x` evaluates it live into a slot and strides by it, and `sizeof(*p)` / `sizeof(p[i])`
  of a pointer to a variable array reads the slot where its operand had no call or volatile read. Walking such a
  pointer (`p + i`, `p - q`, `p[i]`, `++`) strides by the slot throughout.
- **Still left:** a variable array as an element (`int a[n][m]`'s `[m]`, a 2D pointer to one, a 2D type name), one in a
  statement expression or a for statement's first clause, an initializer (C23's `= {}` among them), a goto that leaves
  or enters one's scope, an aligned or register one, a pointer to one as a parameter, a cast to one inside a `sizeof`
  operand, and a compound literal of one. musl's `if_nameindex.c` (`sizeof(T[n])`) and `lsearch.c`
  (`char (*p)[width]`) take.

`tests/tape/variable-length-arrays/scopes.c` (its result clang's at `-O0`, `-O2 -fwrapv` and under UBSan and ASan)
runs blocks in loops with `break`, `continue` and a switch, stack arguments beside them, a thousand turns of a 64 KB
array that would pass the stack's 8 MB if `continue` didn't give it back, a typedef evaluated once, parameters and
gotos; eleven refusals hold the rest. `tests/tape/variable-length-arrays/type-names.c` runs the type names'
lengths (evaluated and not), casts to a pointer to a variable array, and walking one; four refusals beside those
(`sizeof(*p++)`, a cast inside a `sizeof` operand, a parameter's pointer to one, a compound literal of one) hold
what still leaves.

## Strictness (#3820)

Block-scope redeclarations and bodies clang refuses leave (#4710, #4713). A function definition after another
declarator (`int x, f(void) {...}`) leaves, and so does a declaration as an `if`'s, an `else`'s, a loop's or a
`switch`'s body (`tape_cc_substatement`, one test of the body's first token where the head ends), which the path
would otherwise declare in the enclosing block. A block's typedef's, static's or automatic object's name that its own
block bound already (`tape_cc_binding_in_block`) leaves but for a typedef again of the same type that isn't variably
modified (`tape_cc_block_again`, `tape_cc_typedef_again` as at file scope); so does a block's enumerator's, a
parameter's in a function's outermost block among them, and a statement expression's object's
(`tape_cc_stmt_expr_again`). The fast local declaration takes no name bound as anything but nothing or an outer
local. `struct S;` alone in a block declares a new, incomplete `struct S` there (C11 6.7.2.3p7), as a definition in
the block does. The refusals are under `tests/tape/block-redeclarations/`, and
`tests/tape/valid-units/block-neighbours.c` has the forms beside them.

A comma operator in an evaluated constant initializer leaves the tape path
(#4282). Keeping only its right operand could accept a discarded object read,
such as `int z = (x, 1)`, as a constant. The full checker distinguishes those
errors from GNU constant-comma extensions; `-w` cannot suppress this handoff.
Unevaluated operands such as `sizeof` retain their existing handling. The
refusals under `tests/tape/constant-initializers/` cover ordinary and volatile
object reads, static locals, and nested aggregate initializers.

An object declared again where one of its declarations writes `_Alignas` leaves the path (#4749, `TapeCC.alignas_syms`;
past its 32 objects, any object declared again): C11
6.7.5p7 holds its declarations to one alignment and its definition to the `_Alignas` an earlier declaration wrote,
which the full pipeline checks (clang's `mergeAlignedAttrs`, `check_input_alignment_inherit`).
Lists clang refuses for their separators leave (#4707, #4708, #4709). A declarator's parameter list keeps, in its
frame, whether a `,` or the `)` must come next (`TapeDeclaratorFrame.separator`): a parameter right after another
(`f(int a int b)`) or anything but `)` after its `...` leaves. A parameter's brackets with `static` twice, or with
`static` and no size (`[static]`, `[static *]`), leave. A member's declarator without a name is a bit-field's or an
anonymous record's alone (`int a, ;`, `int *;` leave), and a member's qualifiers without a type's specifier
(`const a;`) are implicit int, which the specifiers' end refuses as a declaration's. An initializer list's or a
compound literal's element after another without a comma, or a comma after the list's `{` or another comma, leaves
(`tape_cc_init_separated`: the token before, where the window has it; a run of bytes, `TAPE_RAW_BYTES`, ends with its
comma). Two attributes in one list without a comma, a type name with no specifier (`_Generic(1, :0)`) and a static
assertion's comma without a message leave too. The refusals are under `tests/tape/list-separators/`, and
`tests/tape/valid-units/list-neighbours.c` has the forms beside them.

Fifteen more units the full pipeline refuses leave the path (#4332): `_Alignas` on a bit-field, a parameter
or a register object; a `_Bool` bit-field wider than a bit; an enum without an enumerator; a file-scope name declared
again as another kind of symbol (an enumerator's, a typedef's as an object's or a function's, or theirs as a
typedef's; `tape_cc_kind_changes`, a `_Thread_local` object's too, #4520); `static` on a block's function; a flexible array member initialized, but by an
empty list, in an automatic object or a compound literal, or below a static object's top level (clang's
`CheckFlexibleArrayInit`; `tape_cc_init_sub_frame`); a mode clang doesn't know (`tape_cc_mode_known`; a mode it knows
that the path has no type for still gives an unsupported type); an asm clobber that is no register clang knows
(`tape_cc_asm_clobber`, with the checker's `x86_register_name_valid`); a bitwise atomic builtin on a pointer object;
`__builtin_expect` of a value, or expecting one, that isn't arithmetic (a pointer, array or function
operand is clang's `-Wint-conversion` error, #4379; the refusals under `tests/tape/builtin-expect/` check the
issue's forms); `#undef defined`; and `#pragma push_macro` or
`pop_macro` of a prefixed string. The refusals under `tests/tape/invalid-units/` check each, and the cases under
`tests/tape/valid-units/` the forms beside them that the path still takes.

Specifier sequences clang refuses leave too (#4706, #4711). A tag's specifier or definition after another tag or a
typedef's name (`struct S {..} struct T {..} x`, `T struct S x`, in declarations, members and type names) sets the
specifiers' repeat mark, as a keyword again does; so do `_Atomic(T)`, `_Float16` and `__bf16` beside another type's
keyword, and `_Complex` with `void` or `_Bool`. `_Alignas` between a record's or an enum's keyword and its tag, or
right after a record's body; `_Atomic( )`; a storage class, `_Thread_local`, a function specifier or `_Alignas` in a
type name (`tape_cc_type_name`: `_Generic`'s associations, `offsetof`, `va_arg`); and `_Thread_local` or `_Atomic` on
a tag's declaration alone (-Wmissing-declarations) leave. A qualifier again on one pointer or in a parameter's
brackets (`int *const const p`, `int a[const const]`) is -Wduplicate-decl-specifier's, which `-w` keeps
(`tape_cc_qualifier_again`; the fast declarators' scans hand such a shape to the complex reader). The refusals are
under `tests/tape/specifier-sequences/`, and `tests/tape/valid-units/specifier-neighbours.c` has the forms beside them.
The values of an assignment, a compound assignment, a prefix `++` or `--`, a statement expression and `va_arg` are no
objects (#4719): each is marked `BUSTER_TAPE_VALUE_TEMPORARY` where it stays in memory, so that its assignment, `++`,
`--` or address leaves the unit as clang's "expression is not assignable" and "cannot take the address of an rvalue"
do, a static initializer's `&++x` too. #4720 adds the operand checks beside them: the operand `1 ||` or `0 &&` doesn't
evaluate must still be a scalar; `va_arg` of an incomplete type and an incomplete record's object cast to `void` leave;
a record's cast to another record type, or an incomplete one, leaves (wider: GNU's cast to a union of a member's record
type leaves too); and a `noreturn` attribute on a function type or a pointer to one gives the declaration its own copy of
the function's record marked `BUSTER_TAPE_MARK_NORETURN` (`tape_cc_noreturn_type`), so that converting a pointer to a
function that returns to it leaves as clang's -Wincompatible-function-pointer-types error, while dropping the mark and
taking a function declared noreturn stay quiet. `tests/tape/invalid-units/` has each refusal and
`tests/tape/valid-units/non-object-results.c` the forms beside them.
Clang's other keywords in C leave the path too (#4716): the keyword table (`tape_keywords`, `c_tape_base.c`) has
every spelling of LLVM 23.1's TokenKinds.def that is a keyword in C, C23's `true`, `false`, `nullptr`, `constexpr`
and `typeof_unqual` from C23 and the rest (`_Decimal32`, `_Imaginary`, `_Nonnull`, `__real__`,
`__builtin_FILE`, `__cdecl`, `__fp16`, ...) in every mode, as `TAPE_KW_RESERVED`, which no construct of the generator
starts with: a unit that spells one, as a name or as the keyword, leaves, where it would have left at the undeclared
name before. `__complex` is `_Complex`'s spelling, and `__builtin_bit_cast` a keyword of its own
(`TAPE_KW_BIT_CAST`) whose call opens as the builtin's did. A type keyword taken for a parameter's name
(`int f(int _Float16)`: `_Float16` or `__bf16` with another type specifier), `__extension__` after a specifier, and a
thread-local declaration that declares nothing (`int _Thread_local;`, `typedef int thread_local;`) leave too.
`tape_test_keywords` compiles each reserved spelling as an object's name under `-std=c23`, C23's in the other places
a name goes, and the forms the path still writes.

An integer constant expression holds no pointer and no assignment (#4714). The folder (`tape_cc_const_fold`) takes a
cast to an integer type alone, so a pointer cast in an enumerator's value, a bit-field's width, an attribute's argument
or a member's, a parameter's or a type name's array leaves; the engine's integer constants (`tape_cc_constant_int`'s
case values and static assertions, `tape_cc_const_resolve`'s deferred array sizes) must have an integer type, and a
size whose integer a pointer cast made (`TapeCC.const_pointer_cast`) is no integer constant expression, as one whose
constant condition skips an operand that isn't a constant isn't (`tape_cc_const_skipped`, #4671: a block's array is
variable, another leaves as clang's -Wgnu-folding-constant, which `-w` folds). An assignment, `++` or `--` in a constant expression (a static initializer's, an
array's size, a case's, a static assertion's) leaves where its value would have folded to a constant
(`tape_cc_effect_found`; `__builtin_constant_p`'s argument may hold one). `tests/tape/invalid-units/` has each refusal
and `tests/tape/valid-units/constant-expressions.c` the forms beside them.

#3817's step 1 makes the path leave every unit the full pipeline would print something for, so that a unit it writes
is one the full pipeline would write silently. A check is the full pipeline's rule where the path holds what the rule
reads, and wider where it doesn't (the unit leaves; the floor above says how many silent units that costs). Each check
is one test where the code is hot, without a branch inside, and a cold function where it isn't:

- **Constants**: a shift's count and a left shift's overflow, a division by zero and a signed overflow, where the
  operation is evaluated (`tape_cc_evaluated`: not in sizeof, a `_Generic`'s unselected association, an operand a
  constant skips, or a statement no path reaches), as clang's run-time diagnostics are quiet there.
- **Prefetch operands (#4290)**: `__builtin_prefetch`'s address and locality operands must be integer constant expressions,
  as the full pipeline reads them. The name's scan (`tape_cc_prefetch_scan`, where the name is read) takes their tokens:
  a floating constant, a call, an assignment, a comma, an identifier or a token outside an integer constant expression's
  list leaves the unit, so `(int)(0.5 + 0.5)` and `(g(), 1)` leave, as an enumerator does (wider than clang, which the
  contract allows). A null-address shape the path folds to an integer leaves unless its tokens are integer ones, and a
  volatile object's address warns (`-Wincompatible-pointer-types-discards-qualifiers`), so `-w` keeps the unit. Binary
  `&` and `*` after a `)` stay in the list, as `_mm_prefetch`'s `((sel) >> 2) & 1` and `(sel) & 0x3` need (RAD Debugger's
  `radsort.h` compiles them with `sel` 0, #4290 CI); the folded value still decides. The cases are under
  `tests/tape/prefetch-operands/`.
- **Unused values and results**: an expression statement or a comma's left operand without an effect, and a
  `warn_unused_result` call's discarded value (`TapeCC.last`'s effects: a conditional's arms' and a logical operator's
  operands' marks join, and `(&g)()` reads g's), also where no path reaches or a constant skips the code, but in
  sizeof's operand, for a warn_unused_result call and a comparison (#4728; a pure or const callee's value there is a
  gap: its shape is a plain operation's, whose -Wunused-value clang keeps quiet there); a library builtin the
  catalogue marks `g` (`rint`: const but under strict exceptions) is const as the full pipeline reads it, and
  `warn_unused_result` on a tag leaves (wider: a tag no discarded call returns); control reaching the end of a function with
  a result (`-Wreturn-type`, from the statements' reachability).
- **Constants' implicit conversions** (`tape_cc_conversion_check`): clang's IntRange rule, an integer a floating type
  doesn't hold, a floating literal made an integer it isn't, and a constant a bit-field doesn't hold, at assignments,
  initializers, prototyped arguments and returns; a conditional's constant arms ride on its value as a summary.
  An integer constant the usual arithmetic conversions make a float or a double (a binary operator's operand, a
  compound assignment's, a conditional's arm beside a floating one: `x + 16777217`, `c ? x : 16777217`,
  `tape_cc_float_operand_check`, `tape_cc_arms_float_check`) is checked as an assignment's (#4726). A constant
  conditional's skipped floating arm that no integer holds marks the value (`BUSTER_TAPE_LAST_SKIPPED_FRACTION`), which
  its conversion to an integer reads (`int x = 1 ? 0 : 1.5`, #4727); a binary operator or a conditional marks the value
  it made through parentheses (`BUSTER_TAPE_LAST_MADE`), so a 0 it made is no literal null pointer constant
  (`(1 - 1)`, `1 ? 0 : 5`); and a float's or a double's constant other than 0 or 1 made a truth (a logical operator's
  operand, `!`'s, a condition) is -Wliteral-conversion's (`tape_cc_imm_truth_floating`).
  Quiet as clang's isSameWidthConstantConversion is: a positive constant exactly as wide as its signed target when it
  is written in hex, octal or binary (#4406, `BUSTER_TAPE_LAST_BIT_PATTERN`), or when a brace's own plain or signed
  char element takes it (#4514, `BUSTER_TAPE_LAST_LISTED`: `signed char t[] = { 1, 226 }`, a struct's
  `{ 200 }`). clang reads the `{` at the conversion's context, which is a list's, so the element of an elided
  brace (`struct { signed char a, b; } s[2] = { 1, 200 }`), a designator's sub-object (`.in = 226`), a comma's value
  (`{ (f(), 226) }`) and a scalar's braces inside an aggregate (`-Wbraced-scalar-init`, which the path doesn't say)
  still leave. The 16-entry static run takes such entries in unsigned char's range (`tape_cc_entry_range`). The full
  pipeline's exemption is wider than clang's: it keeps elided and designated elements quiet too.
- **Declarations and attributes**: `target("default")`, `diagnose_if`, `fallthrough` on a declaration, `f(...)`, a
  member after a flexible array member or of a name already taken, a qualifier in an array's brackets that isn't a
  parameter's outermost, `[*]` in a definition, a tag of another kind, an enum defined again or not yet, `restrict`
  on anything but a pointer to an object, `main`'s parameters (and a static, variadic or one-parameter `main`, and a
  variable named `main` with external linkage unless `-ffreestanding`: clang's `-Wmain`, #4383), a library
  function's first declaration with external linkage that clang's builtin of the name rejects
  (`tape_cc_library_declaration`, #4383: the prototype comes from the full pipeline's catalogue by
  `CTapeRequest.library_prototype`, where the unit's language and options enable the row, and the path reads it into
  handles, `tape_cc_library_type`; a function of an incompatible type is `-Wincompatible-library-redeclaration` and
  an object "redefinition as different kind of symbol"; a prototype naming a `FILE` the unit hasn't declared at file
  scope is `-Wbuiltin-requires-header`, and one the path doesn't read, a `_Complex` or a typedef'd type in a block,
  leaves too; a header's compatible prototypes go on), an attribute on a
  declaration after its symbol's definition (wider: even one the definition had; an object's `extern` declaration's
  `weak` after its tentative definition is dropped silently, as clang drops it, #4703), `weak` on a typedef, `stdcall`
  (x86-64 ignores it), a function declared without a prototype and with parameters, arguments passed to one
  without a prototype (`-Wdeprecated-non-prototype`: the call's old-style branch, the redeclaration's), a const
  automatic object without an initializer (`-Wdefault-const-init-var-unsafe`), a specifier
  repeated or
  that doesn't combine, specifiers without a type, a declaration that declares nothing (or a tag's with a storage
  class or a qualifier), a register object's address, a weak declaration with internal linkage or none (an automatic
  object's: one test with the redeclaration's), an unnamed parameter in a definition before C23, a noreturn
  function's return or reachable end, a parameter list with a comma before its `)`, and one that names two parameters
  alike (`tape_cc_params_named_twice`: AVX-512 CD's conflict detection over the list's names, 16 at once, after the
  `)`). Also (#4343): a member's storage class, `_Thread_local` or function specifier, a parameter's `_Thread_local`
  or `inline`, `_Thread_local` with `auto` or `register`, `_Alignas` of an incomplete type, an `_Atomic` of void, an
  incomplete type, an array, a function or a qualified type (wider: an operand other than keywords, qualifiers, `*`,
  a typedef's name or a tag, read from its tokens by `tape_cc_atomic_type_name`), a subscript of a pointer to a
  function, a pointer to a prototyped function converted to one without a prototype where a parameter isn't its own
  default promotion or the prototype is variadic, a `format` attribute whose string index isn't a parameter that
  points to a character type or whose first data argument isn't 0 or the one after a variadic function's last
  parameter, and `packed` with arguments. `__func__`, `__FUNCTION__` and `__PRETTY_FUNCTION__` are keywords, as clang's are (`TAPE_KW_FUNC_NAME`), so no
  declaration, member, label or parameter takes one as its name.
- **Attributes' subjects and deprecation** (#4344, `tape_cc_attribute_subject`, cold): an attribute clang takes on
  some declarations alone and ignores elsewhere (`-Wignored-attributes`). noinline, cold, hot, leaf, returns_twice,
  no_instrument_function, const, pure, always_inline, malloc, artificial and nonnull are a function's alone (a
  pointer to one, a typedef of its type, a member or a parameter is not); malloc wants a pointer result, artificial
  an inline function, and nonnull a prototype, a pointer at each index it names and (without indices, unless
  variadic) a pointer parameter. nothrow, format and noreturn are a function's or a pointer to one's, nonstring a
  character array's or a pointer to a character's, and used a function's or a defined object's with static storage.
  A format archetype clang doesn't know (`format(nope, ...)`) and an attribute or `_Alignas` before a tag's keyword in
  a declaration of the tag alone leave too. One test of the declarator's flags (a function's asks for malloc,
  artificial and nonstring alone) guards the check, folded into packed's for members. A deprecated or unavailable
  function's designator leaves where its address is taken (its decay, `&`) as its call does
  (`-Wdeprecated-declarations`); a deprecated object, tag, member or parameter leaves where it is declared, and a
  deprecated typedef's name is bound as no type's (`TAPE_VALUE_DEPRECATED`, #4252), so that it leaves where it is
  used and stays where it isn't (clang's `avx512bf16intrin.h` declares `__bfloat16` so in every unit that includes
  `immintrin.h`),
  and a definition of a function with a nonnull pointer parameter leaves for the null comparisons and truths clang
  finds in the body (`-Wtautological-pointer-compare`, `-Wpointer-bool-conversion`), both wider than clang, which
  speaks at a use the path doesn't follow. Wider too: nonnull on a pointer to a function, and noreturn on a deeper
  pointer to one. glibc's extern inline definitions of its nonnull functions leave already, for `gnu_inline`.
- **Attributes' arguments and more subjects** (#4717): weak, const, pure, noreturn, used, always_inline, nodebug,
  may_alias and cdecl take no arguments; mode one identifier; error, warning and target one string (adjacent
  literals joined), deprecated up to two, unavailable and warn_unused_result up to one (`tape_cc_attribute_strings`);
  malloc with a deallocator leaves (wider under `-w`, where clang ignores `malloc(free)` but refuses one that is no
  function); and two aliases on one declaration. An alias on a typedef, a block's object, a member or a parameter
  leaves (`tape_cc_declaration_aliased`, and the parameter's and member's one test), as does one whose type isn't its
  aliasee's at the unit's end (`tape_cc_aliases_end`, -Wattribute-alias; wider where clang's lowered types agree). A
  format attribute on a pointer to a function or a typedef of a function's type is checked against that function's
  parameters, and a vector of an enum leaves. The subjects grow by `TAPE_SUBJECT_MEMBER` and `_PARAMETER`: weak on a
  member, a typedef or a tag, visibility on a typedef, and warn_unused_result on anything but a function, a
  function's pointer or a typedef are -Wignored-attributes'. noescape leaves where warnings are on (wider: the path
  doesn't tell a pointer parameter's from another's), as returns_nonnull does anywhere (#4730's), and GNU's spelling
  of nodiscard and maybe_unused, which clang doesn't know, is -Wunknown-attributes'.
  `tape_test_attributes` compiles each of the issue's lines alone and the forms the path writes with clang's results.
- **Vector builtins** (#4298): `__builtin_shufflevector`'s two operands of one element type (their sizes already
  checked), and each selector an integer constant of a type that holds it, from -1 (a don't-care lane) to 2n - 1, or
  unsigned from 0 to 2n - 1; the check runs before both the four-lane route and the generic one. The path takes the
  builtin only in a `nodebug` static function (elsewhere it leaves, as "a name that isn't declared"), so the fixtures
  under `tests/tape/shufflevector/` put each call in one.
- **Addresses and strings**: an array's or a function's designator, or `&x`, as a truth or compared with null (not a
  string literal's, not a weak symbol's), and a string literal compared or added to (a wide one's too, which is in
  `.rodata` by the section's symbol, #4729). A character pointer added to a character literal leaves
  (`-Wstring-plus-char`, #4729): a character constant that fits an int is a `TAPE_CHAR` token, told from its value's
  int as a bit pattern's `TAPE_INT_PATTERN` is, and one a `TAPE_NUMBER` holds (a zero, a signed byte's negative, a
  wide or char32_t literal past int) says so in its number (`BUSTER_TAPE_NUMBER_CHAR`, resp.
  `BUSTER_TAPE_NUMBER_NULL_CHAR`); the literal's mark (`BUSTER_TAPE_VALUE_CHAR`) rides its value until an operator
  makes another value of it (a parenthesis, a cast, a unary or binary operator, a comma or a conditional, a
  `_Generic` arm, a statement expression, an `__extension__` before it), as clang takes only the literal itself, a
  direct operand of the `+`. Only a binary `+` leaves: a compound assignment's, a subtraction's and a subscript's
  don't, in clang or here.
  A char16_t or C23 u8 character constant leaves at the front already (`a UTF character constant` before C23's u8
  reads as a name), under `-w` too. Fixtures under `tests/tape/string-plus-char/`, refused by `test-tape`'s refusal
  table and controlled by one of its programs (which stays on the path at 855 of clang's).
- **sizeof's objects** (#4729): a sizeof's operand is a named object for `-Wsizeof-array-div` and
  `-Wsizeof-pointer-div` where it is a local, a global, a TLS object, an external one read through the GOT (its `IND`
  keeps the symbol) or a variable length array (its slot). As a memory function's whole length (`__builtin_` spellings
  too), sizeof of a pointer is `-Wsizeof-pointer-memaccess`'s where a pointer argument is the same object or address
  (`&s`), a GOT read's by its symbol. A member or a dereference read through a register (`s->p`, `*a`) is a gap: the
  path can't tell it from another of its type, and a match by type alone took RAD Debugger's `radbin_main.c` and
  `lnk.c`, which copy one object's pointer member by another's size and which clang keeps quiet.
- **Fortified memory and string calls** (#4293, `tape_cc_fortify_call`): a call of `memcpy`, `memmove`, `mempcpy`,
  `memset`, `strcpy`, `stpcpy`, `strcat`, `strncpy`, `stpncpy` or `strncat` leaves where clang's `-Wfortify-source`
  could print. The destination must name an object whose extent the path knows, as the full pipeline sizes it
  (`check_common_call_object`): a local of the frame (its binding, found through the frame register), a global (its
  symbol's size), or a global reached through its symbol's address in a register (the GOT's, for a global the unit
  doesn't bind: `IND` keeps the symbol). A constant length, or a string literal source's length to its NUL, that is
  more than the bytes left leaves. A destination that names no object (a pointer read, a member through a pointer), a
  dynamic length and a source that is not a literal stay on the path. `tests/tape/fortify/` holds the issue's units
  and the controls that stay on the path.
  The destination's object is found as far as the path knows it: a local of the frame (its binding, through the frame
  register: the least bytes left in the bindings it is inside, or zero when it is inside none and ends just past one),
  a global (its symbol's size), a global reached through its symbol's address in a register (the GOT's, for a global
  the unit doesn't bind: `IND` keeps the symbol), and an over-aligned local (`IND_SLOT`, whose address decays from its
  slot): an unknown destination leaves when the length is more than the smallest over-aligned local's size.
  Residual, silent where the full pipeline warns, and not in `tests/` (which compares the two): the path has no
  provenance through pointer arithmetic. (1) An address one past an object that is followed by another object's start
  (a local array's end where a neighbour or a parameter's slot begins) is taken as that neighbour's. (2) Arithmetic on a
  global array's address decays to a register with no object, so `gbuf + 4` past `char gbuf[4]` stays silent. A
  compound literal's address is unknown and silent, which the full pipeline's check is too.
- **Precedence** (`TapeCC.last`'s shapes): `-Wparentheses`' bitwise and comparison mix and its assignment as a
  condition, `-Wshift-op-parentheses`, `-Wlogical-not-parentheses`, `-Wparentheses-equality` (unless a macro's
  body wrote the parenthesis, which the front marks), clang 23's chained comparison error, and a conditional whose
  condition is an unparenthesized `* / % + - << >> & |` with a right operand that is a truth, a `_Bool` or a pointer
  (`-Wparentheses`, `-Wbitwise-conditional-parentheses`, #4422: the condition's last operator, as `?` arrives, and
  in a constant expression `TapeConst.truth`; fixtures under `tests/tape/conditional-precedence/`). A unit left for
  `-Wshift-op-parentheses` alone is the reporting variant's ([What the path says](#what-the-path-says-4403)).
- **Comparisons and truths clang knows**: a comparison with a constant outside its operand's promoted range
  (`-Wtautological-constant-out-of-range-compare`, with clang's mixed-signedness hole for `==` and `!=`), an object
  compared with itself (not yet a subscript's element or a member through a pointer), and a conditional of nonzero
  constants, a shift of 0 or a shift of a constant by a constant as a truth (a constant condition's own branch, a
  conditional's and a logical operator's, asks too). Such a value made a `_Bool` (an initializer, an assignment, a
  return, a `_Bool` parameter's argument, `tape_cc_truth_argument`), negated, or a logical operator's skipped operand
  leaves too, and a conditional with such an arm is one (#4730, #4727; wider: clang reads a shift's literals alone,
  so `(U)1 << 100` is quiet there; under -w the unit is written but where a branch tests it).
- **Stack addresses, empty bodies and arrays (#4331)**: a pointer-returning `return` whose value is an address in the
  frame (`ADDR_LOCAL`: `&x`, a parameter's, a compound literal's, a cast or arithmetic of one) or a local array's decay
  leaves (`-Wreturn-stack-address`; under `-w` the unit is written, as the full pipeline prints nothing then). So does a
  pointer returned from a conditional with such an arm, either one: the join keeps no kind for the arm, so the arm sets
  `cc->stack_arm` where it is seen and the return reads it. A local array reached through its slot (a variable length
  one's, an over-aligned one's), whose kind its load drops, marks the register it decays to (`TapeCC.slot_regs`,
  #4668), so that `return a;` and `return a + 1;` of `long a[n]` leave, as does such an array as an arm; a comparison or
  a pointer difference consumes its operand's mark (musl's `getcwd`, `return buf == tmp ? strdup(buf) : buf;`, is
  written), and any other use keeps it, conservatively (`return p + a[0];` leaves). A conditional that is only assigned, or called with, is
  written, as the full pipeline writes it. The rule is wider than
  the checker's: a local struct's array member leaves too, where the full pipeline is silent. An empty statement right after
  a head's `)` leaves (`-Wempty-body`) where the full pipeline warns: an `if` without an `else`, a `switch`, and a
  `while` or `for` followed by a `{`. A loop followed by an `else` is silent in both (its owner is the `if`: musl's
  `src/time/strptime.c`, line 17, is one, and the path writes it; the full pipeline is silent on it too). An `if`'s empty
  then-body that an `else` follows is silent, in a statement expression too (which keeps no control record, and takes
  only an `if` as a head): SQLite's `shell.c` has `if (x.y != N) ; else ...` there, and the path writes it. A switch's
  empty body warns with or without an `else` after it, as the full pipeline does (`if (a) switch (x); else f();`
  leaves). A loop followed by
  a statement on its own line, or on the `;`'s line,
  is written silently here, though the full pipeline warns on the latter and on a statement indented past the loop:
  the path keeps no token lines outside `-g` and no columns, so that is a known gap of #4331, not a checked case. An
  `if` whose `;` stands on its own line leaves though the full pipeline is silent: wider. `sqlite3.c` must stay on the
  path (its `for (...);` loops are followed by statements at the loop's own column), and it does. Two arrays
  compared as objects, not as their addresses, leave (`-Wtautological-compare`, whatever their identity; a string literal's
  is `-Wstring-compare`'s). Pointers of distinct types compared, relationally too (a `void *` is exempt in an equality
  alone, as the full pipeline's rule has it) leave (`-Wcompare-distinct-pointer-types`), tested where the two type handles
  differ. Regressions: `tests/tape/strictness-4331/`, refused by `test-tape`'s refusal table.
- **More defaults (#4730)**: `(void)*p` of a void pointer (`-Wvoid-ptr-dereference`); a conditional of a void pointer
  and a function's pointer (`-Wpointer-type-mismatch`: void joins an object's pointer alone); a compound shift of a
  char, a short or a `_Bool` by its own width or more (`-Wshift-count-overflow`, the count against the left operand's
  type); a stack address cast to a 64-bit integer, which marks `TapeCC.stack_arm` for the return
  (`-Wreturn-stack-address`); a const object as a logical operator's right operand (`-Wconstant-logical-operand`: a
  symbol's value read, a local's wider); a `returns_nonnull` declaration (wider: its calls aren't followed; glibc's
  headers declare none); `cabs`, `cabsf` and `cabsl` in the absolute value family; and the condition fast paths take
  pointers differing by a base `const` only at one level (`const int **` against `int **` is
  `-Wcompare-distinct-pointer-types`). Not yet: `-Wempty-body` after a loop by its next statement's column (the path
  keeps no columns outside `-g`), and a self-comparison through a pointer, of a global array's element or of
  enumerators (each read is its own register, and an enumerator is a constant as a literal is).
- **Qualifiers**: an assignment, `++` or `--` of a const object (a const record's members and a const array's
  elements are const: member access and an array's decay keep the bit), and a pointer's implicit conversion that drops
  its pointee's const or volatile (`-Wincompatible-pointer-types-discards-qualifiers`, nested pointers' too), tested
  where the two types' qualifier bits differ: a handle keeps const and volatile for its base and its first two pointer
  levels (`tape_cc_qualify`; a qualified pointer above them leaves), from the specifiers, the declarator's stars, a
  qualified record's member, an array's decay and a conditional's arms, and a const volatile object isn't folded as a
  const divisor is. The same test, a pointer's target of another type, finds a pointer converted to an
  incompatible one (`-Wincompatible-pointer-types`, `-Wpointer-sign` between signednesses; `void *` takes and gives
  any), and the conversion table finds an integer made a pointer, but for a constant 0, or a pointer made an integer
  (`-Wint-conversion`). The assignment check reads the place's own const at its depth from the handle
  (`tape_cc_own_const_bits`: `int *const p`, `argv[0]` of `char *const *argv`, an array of pointers const themselves,
  a member that is one), and from its object where the handle can't say it (`BUSTER_TAPE_VALUE_OWN_CONST`, a memory
  value's flag a load clears): its declarator's last star
  with const after it, a const in a parameter's brackets, or const on a pointer's typedef (`const LP p`; a typedef or
  typeof of a pointer const itself carries it to its objects) marks the binding, a const record's pointer member,
  and a definition's parameter (`TapeCC.const_params`). Its address is a pointer to it where its handle carries the
  pointer's own const, and leaves elsewhere but as a cast's or sizeof's operand (`(void *)&p`, which says the
  type). A record with a const member, an array of const elements, a pointer member const itself, a const bit-field
  or such a record inside (a union's too) can't be assigned (`BUSTER_TAPE_RECORD_CONST_ASSIGN`, clang's
  `hasConstFields`), and an automatic struct with one, through records but not arrays of them, needs an initializer
  (`BUSTER_TAPE_RECORD_CONST_INIT`, `-Wdefault-const-init-field-unsafe`, as an automatic pointer const itself does).
  A transparent union's parameter takes any member's type, unqualified. A value in
  memory that is no object (`BUSTER_TAPE_VALUE_TEMPORARY`, `tape_cc_not_object`, cold): a record a call, a conditional
  or an assignment gave, a comma's value, a cast's and a unary `+`'s, can't be assigned, incremented or addressed
  (clang's errors); a member keeps the mark, an array's decay drops it (its elements are objects), and a load clears it.
  An array a comma made a pointer in sizeof's operand is `-Wsizeof-array-decay`'s. The marks are stores of a flag,
  branch-free where they ride the hot reductions, and the parameter list's end tests a trailing comma, names alike
  (a conflict over the first 16) and a longer list in one branch to a cold check: the step's count moves -0.017%.
- **Formats** (`tape_cc_format_check`, cold): a call of a printf or a scanf, the library's (the driver's builtin
  metadata marks them, with the format's index) or a `format` attribute's, rides its callee's marks
  (`BUSTER_TAPE_CALL_FORMAT`). A literal format's conversions are read against the data arguments by clang's rules
  (`long` and `long long` apart, `%hd` taking an int but `%hh` no short, `%c` and `%lc` of a `_Bool` or a `_Bool`
  bit-field, a bit-field by its declared type, so a `long` one is no int's, `%n` of no pointer to const, an int
  width), with too few or too many arguments, a conversion clang doesn't take and a `'\0'` in the format; a format
  that isn't a literal is `-Wformat-security`'s without data arguments. A format made from a literal that isn't one
  (a cast's, a constant conditional's arm) and a conditional of a literal and anything else
  (`BUSTER_TAPE_FORMAT_PARTIAL`) leave: clang reads the literal (#4725). A `format` attribute on a pointer to a
  function with static storage marks the pointer's symbol, which its calls name (through the GOT's `IND` too); one on
  a block's or a parameter's pointer leaves (wider: never called). Positional arguments and scanf's sets leave the
  unit: wider.
  The same call bit carries a `nonnull` attribute's parameters (every declaration's, merged; without indices, the
  pointers): a null pointer constant passed there is `-Wnonnull`'s. The functions are kept open-addressed by symbol.
  A declaration's nonnull alone sets the call bit with no format mark, as glibc's `fprintf`, `vfprintf` and `fscanf`
  declarations do (`__nonnull ((1))`); the library's mark still applies to such a function (#4382, the regressions
  under `tests/tape/format-fprintf/`, checked by `test-tape --differential`). A declared `format` attribute keeps its own.
- **Loop hints** (`#pragma clang loop`): the front reads each hint's argument (a state word its category takes, or a
  positive integer literal for a count: a name there is a constant the full pipeline doesn't read) and gives the
  hints to the generator as a `TAPE_PRAGMA_LOOP` token, which joins one pragma's with the next's
  (`tape_loop_hints_combine`: a category's state or count twice, or a count with unroll's state or with disable, is
  clang's error) and wants a for, a while or a do after them. `#pragma unroll`, `nounroll`, `unroll_and_jam`,
  `nounroll_and_jam` and `GCC unroll` (#4248) are the same token, as the full pipeline reads them
  (`c_check_loop_input.c`): a state, or a count alone or in parentheses (unroll's 0 and 1 are its disable). One clang
  drops (tokens after a `nounroll`, or after a count's parentheses) is no hint and clang's `-Wignored-pragmas`: it
  leaves but under `-w`, as does a count with a stray `)` after it (`#pragma unroll 4)`), which clang keeps as the
  count and warns of. Since #4248 the front also reads `licm(disable)`, `assume_safety` for `vectorize_predicate`,
  and `vectorize_width`'s `fixed` or `scalable` after its count or alone (a count without its number).
- **`#pragma weak`** (#4248, `tape_cc_pragma_weak`): `NAME` makes the name's symbol weak from its declaration at the
  pragma or else its first later one, as clang's Sema does; `ALIAS = TARGET` also declares ALIAS as a clone of
  TARGET's declaration (at the pragma, or at TARGET's first declaration) and the unit's end makes ALIAS a weak symbol
  at TARGET's place (the alias attribute's writer). Where nothing declared ALIAS before its clone, the clone is its
  declaration (`tape_cc_weak_clone` binds the name to the weak symbol, `TapeWeakAlias.cloned`'s 8), of TARGET's type
  and kind, which later code uses and declares again as clang's does (`_Static_assert(sizeof(alias) == ...)`, a call,
  an address, `extern` again). An own declaration of another type that nothing uses gives way to TARGET's: clang's
  alias is TARGET's, of its type and kind. What clang decides otherwise leaves: a name nothing declares
  (its warning, nothing under `-w`), a pragma after the name's definition or use (clang passes over it, the symbol's
  linkage fixed where it was first emitted), a static name's, one inside a function, an alias named twice by functions'
  clones (clang's overload set) or declared after two clones (clang's error), an alias
  declared with a type other than its target's and used (clang's calls take the alias's type), or defined, a target the
  unit doesn't define or names by an asm label (the full pipeline looks it up by its C name) or another pragma's alias
  (which clang passes over; a target an alias attribute defines is taken, the writer placing the attribute's alias
  first), an alias whose name is a typedef's or an enumerator's (an ambiguous reference to clang), and an alias's use
  or declaration after a clone made beside its own declaration (an overload set to clang, a use ambiguous and a
  declaration in conflict: the alias's binding is taken away, so the use leaves as an undeclared name's, and
  `tape_cc_weak_again` leaves at a declaration). test-tape's `#pragma weak clones` program runs the clone-declared
  forms and an alias attribute's target against clang's symbols and result.
  An alias named twice by objects' clones is the one clang emits, the clone made first (at the pragma where its
  target was declared, or else at the target's declaration: `TapeWeakAlias.cloned` keeps the order), and the other is
  passed over whatever its target (`CodeGenModule::EmitAliasDefinition` passes over a name already defined).
- **Floating-point pragmas** (#4248, `front_pragma_fp`, `tape_cc_pragma_fp`): `STDC FENV_ACCESS`, `STDC FP_CONTRACT`
  and `STDC CX_LIMITED_RANGE` (ON, OFF or DEFAULT, read unexpanded), `clang fp` (contract; exceptions ignore or strict;
  reassociate and reciprocal off) and `float_control` (push, pop, except, precise on, each of the last two with push)
  are a `TAPE_PRAGMA_FP` token, as the full pipeline reads them (`c_check_fp_input.c`). At file scope or a block's start
  (after other such pragmas or a `#pragma pack`: `tape_cc_block_start` looks back from the pragma for the `{`, and
  `TapeCC.window_block_start` keeps the answer for a window's first token, so that a `{` stores nothing), as clang has
  them, a pragma sets the state that
  the binding with no identifier holds (`BUSTER_TAPE_FP_SLOT`), which the block's end restores as it does a name's;
  float_control's push and pop are file scope's. Where FENV_ACCESS is on or exceptions are strict, outside constant
  expressions (`tape_cc_fp_runtime`: static initializers, case labels and types' constants still fold at translation
  time), the path folds no floating operation or conversion, which then raise their flags and read the rounding mode
  at run time, as clang's constrained operations at -O0 and the full pipeline's `BUSTER_CHECK_FP_ENVIRONMENT` do, and it
  compares `<`, `<=`, `>` and `>=` with the signaling `comisd` and `fcomip` (`==` and `!=` stay quiet). A static
  function deferred to the unit's end is compiled in its definition's state (`TapeDeferred.fp`). The complex range
  and precise on change nothing else the path writes (its complex arithmetic keeps the full range). A contraction
  pragma (`BUSTER_TAPE_FP_CONTRACT`) sets the state's contraction for its block (`BUSTER_TAPE_FP_STATE_CONTRACT`,
  #4252: `tier0_x87_test.c`'s block-scope `FP_CONTRACT OFF` in `main_unit_backend.c`): STDC's `ON`, `clang fp
  contract(on)` and precise on fuse where the target has FMA, `OFF` and `fast` (unfused at -O0) don't, and STDC's
  `DEFAULT` returns to the unit's ([Contraction](#contraction-4451)). `clang fp eval_method` (source, double or extended; an object-like macro whose body is one of
  those names gives it, as clang expands the word) sets the state's evaluation method (`tape_cc_fp_eval`), as clang's
  `UsualUnaryConversions` applies it: a float operand of an arithmetic operator, a comparison, a unary `+` or `-` or a
  conditional's arm is promoted to a double, or a float or a double to a long double, and the result has that type
  (`tape_cc_binary_float`'s class, `tape_cc_binary_f80`, `tape_cc_unary_evaluated`, `tape_cc_arm_evaluated` and the
  joins); constant expressions fold in it. A compound assignment promotes its right operand alone and `++` and `--`
  neither (`tape_cc_binary_held`), so `f += 1` adds floats where `f = f + 1` adds doubles; a variadic argument that is a
  double goes as a long double under extended (a float still as a double, clang's default argument promotion after
  the promotion). `__builtin_constant_p` there answers as clang's evaluator and code do: an argument whose tokens are
  constants, local arithmetic objects that are neither const nor volatile, operators but assignments, `++` and `--`,
  casts to arithmetic types, nested queries and parentheses that aren't a call's (`tape_cc_constant_p_live`) is
  compiled into kept code (`TapeCC.fp_query`), whose operations raise their flags at run time, and a floating operation
  of constants folds there where clang's evaluator folds it: an exact result, an ordered comparison, a NaN's result, a
  cast to an integer or a `_Bool`, a constant's truth (`tape_fp_exact`, `tape_fp_convert_exact`). A constant is 1; after
  a comma's left operand that isn't one it is clang's code's constant (a literal, a nested query's answer), which the
  path tells only where nothing in the argument folded a floating operation (`TapeCC.fp_folded`). Any other argument
  is read into code that isn't kept as elsewhere, and leaves where it would answer 1 (its fold may not be exact).
  After the first such pragma `__FLT_EVAL_METHOD__` is a builtin whose use leaves
  (`front_flt_eval_refuse`): its expansion where a method holds is clang's error, and the path doesn't tell where the
  pragma's scope ends. What leaves: such a pragma anywhere else, tokens after STDC's switch, an option named twice
  (clang's errors); an evaluation method clang doesn't know or a macro's macro for it, after the unit defined or
  undefined `__FLT_EVAL_METHOD__`, and a conditional of an integer arm and a floating one under extended; maytrap,
  reassociation, reciprocals, precise off, a macro's name among clang fp's or float_control's other words; a pop with
  nothing pushed (`-Wignored-pragmas`) and a STDC pragma without its
  switch (clang's warning; under `-w` it is dropped), both taken under `-w`; a floating constant's truth in that state
  outside `__builtin_constant_p`'s argument; in that argument, a double product or quotient near the subnormal range
  (whose exactness the path doesn't read), a long double operation or conversion of constants, a constant after a
  comma where the argument folded a floating operation, and a constant of an argument read into code that isn't kept;
  and an intrinsic header's function in a unit where a pragma changed the state. `test-tape`'s program
  (`tape_test_fp_pragmas`) reads the flags each operation raised and the rounding it found through a function of the
  test's own, against clang's value; another (`tape_test_fp_constant_p`) each query's answer and the flags its argument
  raised; a third checks each evaluation method's types, values and calls.
- **`#pragma clang assume_nonnull`** (#4248, `front_pragma_nonnull`): a begin and its end in the main file, at file
  scope, are a `TAPE_PRAGMA_NONNULL` token that sets `TapeCC.nonnull`. Clang makes a region's pointers `_Nonnull`, which
  changes no code; its `-Wnonnull` then speaks of a null passed to such a function's parameter or returned from it,
  which the full pipeline doesn't, so a function's type (a prototype, a definition, a pointer to one) or a typedef in
  a region leaves, and objects', records' and members' pointers are taken. Clang's errors leave too: nested regions,
  an end without a begin, a region open at its file's end or around an `#include`, and the pragma inside a function.
- **`#pragma GCC visibility`** (#4248, `front_pragma_visibility`, `tape_cc_pragma_visibility`): a file-scope
  `push(default|hidden|internal|protected)` and `pop` keep a stack of 16 (`TapeCC.visibility_stack`). As clang has it,
  a global name declared first while one is pushed takes its visibility unless an attribute names one, a later
  declaration inherits the first's, a name already defined keeps its own, a tentative definition takes the pushed one
  and a static name stays local (`tape_cc_pragma_visibility_apply`, cold, behind `TapeCC.symbol_hooks`, the one test
  of a global declaration that `#pragma weak` shares). What leaves: a pop with nothing pushed
  (clang's error), an unknown visibility or tokens after it (clang's warnings, after which its pop is an error), a
  stack deeper than 16, the pragma inside a function, and a block's declaration in a unit that pushed one. `test-tape`
  reads each function's visibility from the object's symbols.
- **`#pragma GCC poison`** (#4248, `front_pragma_poison`, `front_poison_scan`): the front keeps up to 16 poisoned
  names, each a plain identifier no macro has, and after the pragma every segment and directive line it lexes from a
  file is scanned for them: the pragma sets `TapeFront.word_bound`, which the lexers' one test of their words' room
  reads, to 0, so that every call takes their cold way, `front_lex_rare`, which scans what it read (it has a copy of
  the lexer's core of its own: the call graph allows no recursion). A poisoned name read from a file again
  (code, a macro's arguments, `#if`, `#ifdef`, `#undef`, a `#define`'s line, another pragma, a `_Pragma`) is clang's
  error and leaves, while a macro defined before the pragma still expands to it and a group a condition skips may
  hold it, as in clang. The directives' fast paths that read a name without the lexer (`front_line_name_query`,
  `front_define_simple`, the lazy defines, `front_condition_simple` and `front_condition_tokens`) step aside once a
  name is poisoned (a test of `TapeFront.poison_count` before each), so that the line is the lexer's to scan. A
  macro's name (clang's warning), a keyword, a seventeenth name and a name poisoned again leave.
- **`#pragma pack`** (#4248, `TapeCC.pack`, `TapeRecordFrame.max_align`): a packing of 1 makes each member packed,
  as before; 2, 4, 8 or 16 caps each member's alignment, an aligned attribute's or `_Alignas`'s too, as clang's
  `MaxFieldAlignment` does, while the record's own aligned attribute stays whole. No default warning reads such a
  member (clang's `-Waddress-of-packed-member` is the packed attribute's), so it keeps its type. A record with a member
  below its type's alignment is passed in memory, as the ABI's classification of a misaligned field has it
  (`tape_cc_abi_merge`'s caller). `pack()` and `pack(0)` remove the cap. What leaves: another packing (clang ignores it
  with `-Wignored-pragmas`), a bit-field under a cap above 1, and a packed attribute after the members of a record
  laid out under a cap (`tape_cc_record_pack_after` doesn't redo a capped layout).
- **Pragmas clang passes over** (#4248, `front_pragma_unknown`): a name neither the preprocessor's pragma handlers nor
  the checker's know, without a namespace or in GCC's or clang's, is taken and changes nothing, as clang's
  `-Wunknown-pragmas` (off without a `-W` option) and the full pipeline have it. An unknown `STDC` pragma is clang's
  warning, and the names clang reads but the full pipeline doesn't (`unused`, `clang __debug`, `module`,
  `max_tokens_*`) leave.
- **Operands that aren't evaluated**: an assignment, `++` or `--` in sizeof's, `__alignof__`'s or a `_Generic`'s
  controlling operand, a statement expression's included (`-Wunevaluated-expression`; a declaration's initializer
  isn't one), and `_Alignof` of an expression (`-Wgnu-alignof-expression`; `__alignof__`'s is quiet).
- **Logical operators' constants** (`-Wconstant-logical-operand`): a right operand of `&&` or `||` that is a constant
  other than 0 or 1, its left one an integer that isn't `_Bool`, checked where the right operand already is a
  constant (`tape_cc_logical_constant_check`, cold) and in types' constants. An operator a macro's body wrote is
  clang's quiet one: the front gives such an `&&` or `||` the data 1, as it does a parenthesis, and the lexer's scan
  of each call's kinds gives a text's own the data 0 (`front_text_marks_clear`: the block lexer writes no punctuator's
  data, and a stale slot after a system header's tokens made a text's operator a macro's, #4724). An operand with an
  effect (an assignment's value) isn't folded. Wider: an operator in a macro's argument, an enumerator beside it.
- **`_Generic`'s associations**, read once ahead of the controlling expression's choice
  (`tape_cc_generic_association`): a qualified type or an array's, which no value has after its lvalue conversion
  (`-Wunreachable-code-generic-assoc`); a function's, an incomplete one, one compatible with an earlier association's
  and a second `default` (errors). A qualifier is the type's own where the type name or a parenthesis ends after it,
  or where the name has no `*`.
- **Statements and declarations clang refuses or ignores**: a fallthrough attribute outside a switch or whose next
  statement (past a block's end) isn't a case's label; a named bit-field of no width; an asm label on an automatic
  variable (ignored, with a warning); an asm label that spells clang's name of a function's static object
  (`f.n`, in either order: the asm labels with a '.' and the statics are kept, and the full pipeline refuses the
  pair); a tag new in a parameter list (`-Wvisibility`: the declarators count the lists they have open).
- **Asm labels that spell another symbol's name** (#4620, `tape_cc_labels`): at the unit's end, a labeled symbol the
  unit uses is joined with the symbol of the identifier its label spells and with each other label of that name, so
  the object has one symbol of the name, as clang's: the defined one, else a tentative object, else the first. The
  others' relocations name it, and a call of a static function the unit defines is resolved in place. Two definitions
  (clang's error), two tentative objects of different sizes (clang's has the first's), an object's label naming a
  function (clang reads its bytes), and thread-local storage, binding, visibility or linkage that differ (but for
  clang's local symbol for an external declaration) leave. Only the labels are visited, from a list of 64
  (`TapeCompiled.labeled`; past it, every symbol): glibc's headers label 49 declarations of `sqlite3.c`, which uses 9.
- **`#if`'s conversions**: a negative signed operand the usual conversions make unsigned where it is evaluated
  (the front's `front_reduce`, behind the rare unsigned operand; a shift's operands and the logical operators'
  aren't converted).
- **`#if`/`#elif` overflow** (#4307): evaluated signed negation, addition, subtraction and multiplication, and a
  signed or unsigned left shift that loses bits, leave for the full preprocessor's diagnostic when warnings are
  enabled. Dead operands, unsigned arithmetic wrap and `-w` retain the tape path. The runtime fixtures under
  `tests/tape/preprocessor-overflow/` check each operation's refusal and quiet wrapped result across thread/window
  variants, with signed boundaries and skipped operands as quiet controls.
- **#4333's warnings**, each leaving with warnings enabled and taken under `-w`: a conditional of a pointer and an
  integer that isn't a null pointer constant, under a constant condition or not (`-Wconditional-type-mismatch`); an
  extern object's initializer at file scope, thread-local or not (`-Wextern-initializer`); a cast to a pointer of an
  integer narrower than it, but `_Bool` and a constant (`-Wint-to-pointer-cast`; wider: an enumeration's value);
  `-INT_MIN` or `-LLONG_MIN` of constants where it is evaluated (`-Winteger-overflow`, in the constant evaluator too,
  which leaves under `-w` as its binary operators' overflow does); `+` or `-` of an array and an integer that is the
  whole of sizeof's parenthesized operand (`-Wsizeof-array-decay`: the sum marks its value with
  `BUSTER_TAPE_LAST_ARRAY_DECAY`, which parentheses keep and any other operation drops, and sizeof leaves where its
  operand still has it; a postfix operator after the parentheses, Lua's `sizeof((buff + DIBS - n)[0])` (#4604), and a
  later `+` or `-` of that pointer, `sizeof(a + 0 + 1)`, stay, as clang is quiet on both); `#pragma once` in the main
  file (`-Wpragma-once-outside-header`; under `-w` the main file isn't marked, as the full pipeline marks none); a
  `#pragma clang diagnostic` of a warning group the full pipeline's catalog doesn't know
  (`-Wunknown-warning-option`: the driver's `C_TAPE_QUERY_HAS_WARNING`, `-Weverything` beside it; without the query
  every group leaves). `tests/tape/warnings/` has the units, `test-tape`'s refusals and a run case of quiet controls;
  the differential compiles them too, the unknown group's among them, which `test-tape` (no query) can't tell.
- **Default warnings the command can't print** (#4733): the plain unit's leaves for a default warning say its family
  (`tape_cc_bail_quiet`, `BUSTER_C_TAPE_QUIET_*`), and the unit stays where the command turns that family off: `-w`,
  `-Wno-everything`, or `-Wno-` of the group or a parent of it (the driver's `check_driver_tape_quiet` asks the full
  pipeline's `check_diagnostic_may_report` of each, `CTapeRequest.quiet_families`; a command without warning options
  asks nothing). The families: `-Wconstant-conversion`, `-Wliteral-conversion`, `-Wbitfield-constant-conversion`,
  `-Wimplicit-const-int-float-conversion`, `-Wpointer-bool-conversion`, `-Wformat`
  (with its children), `-Wtautological-constant-out-of-range-compare`, `-Wnonnull`, `-Wsizeof-pointer-memaccess`,
  `-Wsizeof-array-argument`, `-Wconstant-logical-operand`, `-Wincompatible-pointer-types-discards-qualifiers` (a
  qualifier dropped; a nested one's still leaves), `-Wdivision-by-zero`, `-Wdeprecated-declarations` (not an unavailable
  function's), `-Wvarargs` (a va_arg of a float, a _Bool, a small integer or its enumeration, or an array type,
  #4858; a _BitInt narrower than int leaves wider, at its class), and a truth clang knows
  (`-Wpointer-bool-conversion`, `-Wtautological-constant-compare` and `-Wint-in-bool-context` all off). An error by
  default (`-Wint-conversion`, `-Wincompatible-pointer-types`) and a leave
  for what the path doesn't read still leave; a `#pragma clang diagnostic warning` that turns one back on is the front's
  leave. The lane cache's options hash holds the mask. `test-tape`'s `tape_test_warning_errors` has the cases; the
  differential holds `-w` and the families' `-Wno-` options at 0 differ, and the correctness row pins `-w` over
  `tests/` (1,512, 1,343 before) and c-testsuite's programs (207, 202 before) and `-Wno-everything` over `tests/` (1,164,
  993 before); musl's `src/` writes 1,472 under `-w` either way. With the constant-conversion leave gone under
  `-Wno-constant-conversion`, a missed warning showed: a value whose truth clang knows (a shift of constants or of 0, a
  conditional of nonzero constants) made a `_Bool` by an initializer, an assignment, a return or an argument
  (`-Wtautological-constant-compare`): an int's or a long's conversion to `_Bool` is now a target the check reads
  (`tape_conversion_targets`), suspect where its shape has `BUSTER_TAPE_LAST_CONSTANT_TRUTH`, and the unit leaves
  (`tests/tape/warnings/constant-truth-bool.c`). And with the division by zero's leave gone under `-Wno-division-by-zero`,
  a condition whose constant comes after a tested operand, `n && 1` or `n || 0`, was taken for that constant, which left
  an if's other side unreached and missed `-Wreturn-type`: `tape_cc_condition` drops a constant whose value has jumps
  to the other side (`tests/tape/warnings/tested-constant-condition.c`).
- **Unselected `_Generic` associations** (`cc->detached`): the run-time diagnostics (a shift's count, a division by
  zero) speak there even under a constant condition that skips them, as clang's queue does for code its CFG doesn't
  hold (`tape_cc_diagnosed`), but not in sizeof's operand or a constant expression.
- **Specifiers and declarators**: `_Noreturn`, `__int128` or `_Thread_local` twice, a signedness on `void`, `_Bool`
  or a floating type; an object-like macro's body right after its name (`-Wc99-extensions`, the front's #define);
  a `#pragma pack(push)` open at the unit's end (`-Wpragma-pack`); a `void` parameter beside others; `...` without a
  comma before it; an array of an incomplete element (an array without its size among them); a `nonnull` index past
  a non-variadic function's parameters; a message-less `_Static_assert` before C23 (`-Wc23-extensions`,
  `tape_cc_static_assertion_end`), a const or volatile on a function type (`-Wignored-qualifiers`,
  `tape_cc_spec_type`), a `packed` attribute on an object, a typedef, a parameter, a local or a function
  (`-Wignored-attributes`, `tape_cc_attribute_subject`: a record's and a member's keep the path's), and a
  declaration after a case, default or goto label or a label at a compound's end before C23 (`-Wc23-extensions`,
  `tape_cc_label_followed`; an `__asm__` statement there is none, #4252, though its keyword is in the declarations'
  range); each leaves where the command can print its family (`tape_cc_bail_quiet`'s
  `BUSTER_C_TAPE_QUIET_*`, #4744) and stays where it turns that family off (`-w`, `-Wno-everything`, a `-Wno-` of
  the group), the full pipeline's warnings.
- **Statements and operators**: a switch on a value known to be 0 or 1 (`-Wswitch-bool`: the condition's truth shape
  or a `_Bool`), a switch on a constant no case matches and no default catches (clang's no-case warning, in no group:
  the folded value the switch kept, or a const object's read in its condition, whose value the path doesn't keep, #4744),
  a pointer's compound assignment of anything but an integer added or subtracted (`p -= q`; a 128-bit
  integer is an index narrowed to 64 bits, as clang has it, #4205), and a pointer given to any object's compound
  assignment but a `_Bool`'s (`x += p`).
- **Redeclarations a block takes part in** (`tape_cc_block_redeclaration`, cold): a function or an extern object
  declared in a block is listed, and its declarations after that, at file scope too, are compared with the symbol's
  type (clang's conflicting types; an unprototyped function takes any function of its result). A file-scope
  redeclaration of a symbol no block declared isn't compared, since that would cost every definition after its
  prototype. An object declared thread-local by one declaration and not by another is an error.
- **Builtins and attributes**: va_arg of a pointer that isn't a va_list's, `__builtin_assume` of a value that isn't
  scalar, `__builtin_prefetch`'s access or locality that isn't a constant in range, and a `warn_unused_result` typedef
  (the full pipeline makes the calls of its functions must-use ones; the path's call marks don't carry that).
- **Hints' operands** (#4207): `__builtin_assume`'s operand and `__builtin_expect`'s second argument are read as code
  that isn't kept, which the diagnostics take as evaluated (`TapeCC.hinted`: clang's checks speak there). An
  assignment, `++`, `--` or a call of a function that is neither const nor pure in `__builtin_assume`'s operand is
  clang's `-Wassume` (the operand is dropped), and leaves unless `-w` is given; in `__builtin_expect`'s second
  argument it leaves, since clang runs that argument only where it can't fold the first (a const local's value or an
  address compared it folds, and the path doesn't). Either hint's name that its `(` doesn't follow leaves. Wider: a
  builtin's call counts as an effect, as a const one doesn't for clang. A volatile object's read there is an effect
  too (#4196), as clang's `-Wassume` takes it, outside `sizeof`'s operand: in decay's slow way
  (`tape_cc_volatile_read`), discarded (`tape_cc_discard_volatile`), and as a binary operator's operand, which it reads
  in place (`TapeCC.hint_volatiles`, one more bitwise term in the operator's rare test). The full pipeline doesn't
  say `-Wassume` for any of these.
  The code isn't kept, so a plain `-c`'s object names no symbol only a hint's operand reads, as clang's at `-O0`
  doesn't; the full pipeline's does, so a link's unit keeps such a symbol as it keeps a discarded address
  (`tape_cc_keep_symbol`: an address, a read and a pure call there) and leaves where its object neither defines nor
  refers to it.
- **Names and records declared again**: an enumerator whose name a file-scope declaration already has, or with a
  mode; a file-scope typedef named again with another handle that isn't the same type (`tape_cc_typedef_again`:
  arrays' sizes and functions' prototypes count, a builtin typedef's type too); a struct that ends with a flexible
  array member (its record is marked FLEXIBLE) before another member (`-Wgnu-variable-sized-type-not-at-end`).
- **Diagnostics and declarations' attributes**: a `#pragma clang diagnostic` that turns a warning on (or makes one an
  error): the front takes `ignored`, `push` and `pop` alone, since clang has many warnings off that the path doesn't
  look for. A deprecated or unavailable function's call (`BUSTER_TAPE_CALL_DEPRECATED`, beside the format mark's
  test), a deprecated enumerator where it is declared (wider: clang speaks where it is used), and `_Alignas` on a
  typedef or a function (the declarations' existing attribute tests), and `_Alignas` asking less than a file-scope
  object's type's alignment (beside the weak attribute's test). An attribute GCC knows (a GCC spelling in clang's
  `Attr.td`) between a function definition's declarator and its body is clang's `-Wgcc-compat`, and clang's own
  there (`no_builtin`, `no_sanitize`, ...) aren't (#4252, `tape_cc_definition_attributes`, cold: a declarator that
  attributes end after its own parameters clears `TapeDeclarator.function_params`, which a definition tests already,
  and sets `attributes_after`; the refused path reads the names back from the header `tape_cc_header_take` keeps, and
  a header longer than it keeps, `BUSTER_TAPE_PRETTY_HEADER`'s tokens, leaves); under `-w` the path takes either.
- **Objects and builtins**: `*` of a null pointer constant where clang's run-time diagnostics speak
  (`-Wnull-dereference`: the dereference's own case for a constant, from the unary operator alone, not `->`), an
  atomic builtin that changes a const object, and a builtin function's name cast to void instead of called.
  `__alignof__` of a name or a member is its declaration's alignment in clang (an `aligned` attribute's, even below
  the type's; a packed record's member's 1): once a unit declared an alignment (`aligned`, `packed`, `_Alignas`,
  `#pragma pack`: `TapeCC.declared_alignment`) `__alignof__` of an object leaves, but of a file-scope array's name
  alone (`x` or `(x)`, no postfix operator after it) whose declarations asked an alignment above its type's: the
  largest asked, which its symbol keeps (`TapeObjSym.align` under `BUSTER_TAPE_SYM_ARRAY_ALIGN`,
  `tape_cc_alignof_declared`; #4252, `x86_target_forms.c`'s `aligned(64)` tables in static assertions,
  `tests/tape/selfhost/alignof-declared.c`). An array asked below its type's, one reached through the GOT and an
  element leave. Before, every name's and member's is its type's. It wrote the type's alignment before (8 for an
  `aligned(16)` object), a wrong value, not a diagnostic.
- **`__builtin_constant_p`** (#4122): its argument is read as a constant expression's (`TapeCC.constant`: its
  operations' diagnostics as where they are evaluated, a GOT object's name its symbol) into code that isn't kept, as
  clang doesn't evaluate it, and `tape_cc_constant_p` answers where it is sure of the full pipeline's answer, which
  is clang `-O0`'s: the argument made no code, and its value is an arithmetic or null pointer constant or a string
  literal itself (1), or a local scalar or array, an object's or a function's address, or a global pointer, array or
  function (0). An argument that isn't a constant and reads a parameter or a local variable that isn't const, every
  operand evaluated, is 0 too (#4252, `tape_cc_constant_p_runtime`: `linux/swab.h`'s `*p` and `(__u32)(*p)`,
  `tests/tape/selfhost/constant-p-loads.c`): its tokens are such names, constants, `*`, subscripts, casts and the
  operators that evaluate both operands but `&` (clang folds `&x - &x`), so that clang's evaluator, which can't read
  such a name, folds nothing, and the full pipeline's loads of it nothing sees. The rest leaves: an operand that makes
  other code (an effect, a call, a load through a global pointer; a string literal's element, which the path folds and
  the full pipeline doesn't), a global integer (the full pipeline reads it, through a symbol that may be weak), a const
  object's value (clang reads a constant initializer and answers 1, the full pipeline 0; a const local pointer's or
  array's too) but a const parameter's, which has no initializer (0, `BUSTER_TAPE_LOCAL_PARAM`: #4252,
  `linux/swab.h`'s `__swab`, `tests/tape/selfhost/constant-p-parameter.c`), and a constant after a comma's left
  operand that isn't a constant or a volatile read the code that isn't kept skipped (`TapeCC.unseen`: clang's fold stops there, and the full pipeline then answers 0 for
  a pointer and for an effect). In a type's constant (an array's size, an enumerator's value) it leaves with that
  reader's reason. `-Wunsequenced` doesn't visit the argument, as clang's check doesn't (`c_tape_sequence.c`). In the
  program's floating-point environment an argument without an effect is code that is kept (#4248, "Floating-point
  pragmas" above).
- **Unevaluated strings**: clang reads a `_Static_assert`'s message and an attribute's string arguments unevaluated
  (`ParseUnevaluatedStringLiteralExpression`). A numeric escape there (`\x`, octal, `\0`) is its error, and an
  encoding prefix (`L`, `u`, `U`, `u8`) its `-Winvalid-unevaluated-string`; simple escapes and universal character
  names are taken. The front marks a literal with a numeric escape or a `u8` prefix (`TapeString.flags`,
  `BUSTER_TAPE_STRING_*`: its decoding's escape branches, a stringizing's included, set them, and a `u8` literal is
  decoded for its mark), and the message's loop, the section's, visibility's and alias's readers and
  `tape_cc_skip_parens` (every other attribute's arguments) test it with the prefix (`tape_cc_unevaluated_string`):
  a string inside an attribute's expression is evaluated by clang and leaves for nothing.
- **Visibility again**: a visibility attribute unlike an earlier declaration's own (`default` after `hidden` too) is
  clang's error; `internal` is `hidden`'s to clang and to the object. The attribute's reader marks every visibility
  (`BUSTER_TAPE_ATTR_VISIBILITY`, `default` too) and `tape_cc_global_symbol` keeps on the symbol that one was given
  (`BUSTER_TAPE_SYM_VISIBLE`) beside its hidden and protected bits, which a later one must match.
- **Universal character names outside literals**: clang refuses one of a basic character, `$`, `@` or `` ` ``, a
  control character or a surrogate, also in a skipped group (but not past U+10FFFF, nor with too few digits, nor in a
  literal or a comment there), and `\N{...}` naming a basic character. In live text the front's stray backslash
  before `u`, `U` or `N` leaves (wider: any name, a macro's body's too, though C allows a letter's in an identifier,
  which the path's identifiers don't take). In a skipped group the mark scan (`front_skip_mark`) and the block walk
  (`front_skip`) add a backslash before `u`, `U` or `N` to the bytes they stop at, and the cold `front_skip_name`
  reads the digits outside literals and comments: `\N{`, a splice among them, a point below U+00A0 or a surrogate
  leaves.
- **Division by a const object's zero**: clang folds a const object's initializer where it divides, and a zero is
  `-Wdivision-by-zero`. The division's divisor test (beside the constant 0's) sends a const object at a constant
  place to the cold `tape_cc_const_zero`: a static one's bytes, an element's or a member's of one too, and one
  reached through the GOT or a thread's (the `IND` keeps its symbol), are read where its initializer wrote them, so
  a tentative or an undefined one isn't folded, as in clang; an automatic one's binding is marked
  (`BUSTER_TAPE_LOCAL_CONST_ZERO`) where its initializer was the constant 0 (`TapeCC.init_zero`), or for an
  aggregate whose initializer was constants (`TapeCC.init_runtime`; wider: any element or member). Wider: a const
  volatile object, which clang doesn't fold; a miss: a divisor clang folds through arithmetic, a cast or a unary
  operator (`x / (k - 5)`, `x / (int)k`), and a thread-local one a zero initializer left in `.tbss`.
- **A sizeless local array's designators** (#4252, `tape_cc_count_initializers`): a local array or a compound literal
  without a size is sized by looking ahead over its initializer's tokens. An array designator whose index is a
  literal or a name bound to an integer constant (an enumerator: `main_unit_backend.c`'s
  `executions[] = { [INTERPRETER_OK] = ... }`) moves the next element's index there, and the size is the highest
  index reached, as clang's; another index (an expression, a const local, a negative one), a range or a designator
  with another after it leaves. `tests/tape/selfhost/designated-arrays.c` has each taken form.
- **Initializer overrides** (`-Winitializer-overrides`, #4203, #4218): without a designator a list's entries go
  forward through the object and none writes what an earlier one did, so the walk keeps only where its entries since
  its last jump started (`TapeInitTrack`, in bits: a bit-field's place is its first bit). A jump is a designator for a
  place other than the walk's next, or a braced list that closed before its end (the rest of its sub-object is zero,
  not written); it appends those entries as a run to the walk's log, `TapeCC.init_spans` and `init_kinds`, in the
  walk's order: one store, whatever order the designators come in (`tape_cc_init_jump`). A run ends at its innermost
  frame's cursor, or at that frame's end where it is full, not at an outer frame's next member: what lies between is
  padding, which a run that went back over it would count as an override clang doesn't see (#4252,
  `tape_cc_init_position`; `main_unit_types.c`'s tables). Once a jump goes below the
  highest place a jump left, a braced list that may meet a run is logged too, since it replaces its whole sub-object
  (`tape_cc_init_braced`), and so is a local's record's value. The walk's end asks the log at once
  (`tape_cc_init_resolve`): runs that go down, or that sorted by their starts don't meet, override nothing; otherwise
  the endpoints are radix-sorted by place into segments, and sweeps of the log in the walk's order, a union-find
  skipping marked segments, mark each segment's earliest run and its latest run or list: a run that finds a later
  mark was overridden. A string's or a record's value is one entry for its whole sub-object, a union's entry spans
  the union. Compound literals' walks keep theirs in `TapeCompound`. Nothing is logged where no designator goes
  back; a designated entry pays for its place and its target's, and 4,096 designators going down cost what as many
  going up do ([measured](#initializer-overrides-under--w-4203-4218)).
- **GNU range designators** (#4252, `tape_cc_init_range`: `executable.c`'s and `c_preprocessor_impl.c`'s tables):
  `[low ... high] = value`, the last designator, in a static object's array of scalars, gives each element the value,
  read once (an address constant's one string, as clang's). It is a run from low to high + 1 for the overrides' walk,
  which goes on after high. An automatic object, an element that is an aggregate, a braced value, a range before
  another designator and a compound literal's range leave; an empty range is clang's error.
  `tests/tape/selfhost/range-designators.c` runs them.
- **Enumerators past `INT64_MAX`** (#4252, `tape_cc_enum_body`: `linux/perf_event.h`'s `(__u64)-32`): an unsigned
  constant's value past `INT64_MAX`, or one counted on from it, makes the enum unsigned long where no enumerator is
  negative, as clang does, every enumerator of that type (`tape_cc_enum_retype`), and a packed one stays so. One
  counted past `INT64_MAX` or `UINT64_MAX`, or a negative enumerator with them, is clang's `-Wenum-too-large` and
  leaves. Their `-g` values are written the long way (`tape_dwarf_enum_write`).
  `tests/tape/selfhost/enum-past-int64.c` runs them.
- **Atomic min and max** (#4252: `foreign_link.c`'s `__atomic_fetch_min`, `foreign_debug_strings.c`'s
  `__atomic_fetch_max`): `__atomic_fetch_min`, `_fetch_max`, `__atomic_min_fetch` and `_max_fetch` take the bitwise
  ones' `lock cmpxchg` loop, the new value the old one's `cmp` and `cmov` with the operand by the object's signedness
  (`cmovg`, `cmova`, `cmovl`, `cmovb`), the result the old or the new. An object narrower than int takes
  `c_tape_atomic.c`'s loop, which extends the old value at the loop's top and the operand by the object's signedness
  (part 16), and a pointer object is clang's error. `tests/tape/selfhost/atomic-min-max.c` runs them.
- **The other atomic builtins and memory orders known at run time** (#4252, part 16:
  `c_builtin_atomic_rmw_helpers_test.c`'s oracle, in `main_unit_backend.c`; `c_tape_atomic.c`, bound late by
  `CBuiltinId`): the `__sync` family (the read-modify-writes and their `_and_fetch` forms, nand's too, `__sync_swap`
  and `__sync_lock_test_and_set` as exchanges, `__sync_bool_compare_and_swap` and `_val_` as one `lock cmpxchg`,
  `__sync_lock_release` as a store of 0), `__atomic_fetch_nand`, `_nand_fetch`, `_fetch_uinc` (0 where the old value is
  at least the operand) and `_fetch_udec` (the operand where it is 0 or above it), each a `lock cmpxchg` loop
  (`tape_cc_atomic_loop`) on an integer object of any width; `__atomic_test_and_set` as an `xchg` of 1 into the byte,
  its result whether it was nonzero, and `__atomic_clear` as a store of 0, then `mfence` at seq_cst.
  Every atomic builtin's order goes through `tape_cc_atomic_orders`. A constant must be an integer in `int`'s range,
  in the operation's set, or it is clang's `-Watomic-memory-ordering` (`Sema`'s `isValidOrderingForOp`), which leaves
  but under -w. One known only when the code runs is discarded and taken as seq_cst: x86's code differs by order only
  for a store, and seq_cst there is `mov` then `mfence`; clang's switch takes `xchg` for it and `mov` for the others.
  clang warns of `__sync`'s nand (`-Wsync-fetch-and-nand-semantics-changed`) and the full pipeline doesn't; the path
  follows the full pipeline. A pointer object and a const one leave. `tests/tape/selfhost/atomics.c` runs them all at
  every width and signedness.
- **`_Float16` and `__bf16`** (#4252, part 16: `c_builtin_atomic_rmw_helpers_test.c`'s unions of their bits, in
  `main_unit_backend.c`; `c_check_builtin_float_test.c`'s constants, in `main_unit_check_builtins.c`; `c_tape_half.c`):
  a type of its own (`TAPE_TYPE_HALF`, `__bf16`'s `bit_width` `BUSTER_TAPE_HALF_BF16`; the two share a keyword kind and
  `TapeCC.id_bf16` tells them apart), 2 bytes aligned to 2, of `TAPE_CLASS_HALF`, which moves the bits alone (movzx and a
  16-bit mov, `tape_cc_half_store`) and is in no class set: arithmetic, comparisons, truths, conversions to or from any
  other type, parameters, arguments and returns leave. A record's merge takes its class as SSE (with a short, INTEGER),
  as clang does (`tests/tape/linked/small-types-*.c` passes them each way); a vector of them, which the intrinsic
  headers declare, is the unknown layout's, as before. `__builtin_nanf16`, `_nansf16`, `_inff16`, `_huge_valf16` and
  `__float128`'s `_nanf128`, `_nansf128`, `_inff128`, `_huge_valf128` are constants (`tape_cc_builtin_nan_wide`: APFloat's
  `makeNaN` of the payload, which `tape_nan_payload` now reads to 128 bits). `tests/tape/selfhost/halves.c` runs them.
- **Atomics of floating objects** (#4252, part 16: the same oracle; `c_tape_atomic_float.c`, after `c_tape_vector.c`):
  `__atomic_exchange_n` of a float or a double, and `__atomic_fetch_fmaximum`, `_fmaximum_num`, `_fminimum` and
  `_fminimum_num` of a float, a double, a `_Float16` and a `__bf16`, each a `lock cmpxchg` loop of the bits whose new
  value is clang 23's lowering's bit for bit: `maxss`/`minss` of the old value and the operand, the sign fixed by the
  old value's, the old value where it is a NaN (the operand for a `_num`, then the old where the operand is one). A
  `_Float16`'s with AVX512-FP16 is that in half precision (the pick by `ucomiss`, the 16-bit masks); without it F16C's
  conversions each way; a `__bf16`'s AVX512-BF16's `vcvtneps2bf16` rounding of each side and back (the loop compares
  the bits it loaded: clang's, comparing the old value converted, loops forever on a signaling NaN or a subnormal,
  which the oracle avoids). The target features that pick the code are `BUSTER_C_TAPE_FEATURE_F16C`, `_AVX512BF16`,
  `_AVX512FP16` and `_AVXNECONVERT` (the driver's query); a `__bf16` without AVX512-BF16 and VL leaves.
  `tests/tape/selfhost/float-atomics.c` runs every pair of the oracle's values; `bf16-atomics.c`, compiled for Cooper
  Lake (the driver programs' cases may name their own `-march`), checks clang's hash where the processor has AVX512-BF16.
- **`ext_vector_type`** (#4252, part 16: `ir_simd_model_test.c`'s `ReferenceVector`, in `main_unit_backend.c`): on a
  typedef, a vector of N elements (a power of two, 16, 32 or 64 bytes) as `vector_size`'s of as many bytes, but a type of
  its own (`BUSTER_TAPE_TYPE_EXT_VECTOR`, which `tape_cc_record_copy_compatible` keeps from a `vector_size`'s), so that
  initializers, subscripts and the operators are the same, and what only it does (a scalar's cast, its splat, a swizzle,
  logical operators, another count's padding) leaves. `tests/tape/selfhost/ext-vectors.c` runs one.
- **`__builtin_flt_rounds`** (#4252, part 16: `c_builtin_rounds_helper_test.c`'s, in `main_unit_backend.c`): `fnstcw`'s
  rounding field as clang's `llvm.get.rounding` maps it. `tests/tape/selfhost/flt-rounds.c` runs each mode.
- **128-bit integers for parameters of other types** (#4252: `assembler.c`'s `link_add_fixup(..., addend)` passes an
  `__int128` for an `int64_t`): an `__int128` or `unsigned __int128` argument for a parameter of another integer,
  floating or long double type is converted first, as an assignment's value is (the floating ones by libgcc's
  helpers, called while the arguments before it wait in their registers), with the same checks: a constant the
  conversion changes is clang's `-Wconstant-conversion` and a pointer parameter its `-Wint-conversion`, which leave. A
  complex parameter's still leaves. `tests/tape/selfhost/wide-arguments.c` runs the integer ones, and
  `tests/tape/linked/wide-caller.c` (`--cross-check`) every kind, each against the casts' values.
- **The -Wall variant's member stores** (#4745): the plain unit's fast statement `p->f = y;` loads `y` into r10, as
  the general path does, so the -Wall unit, which has no fast statements, writes its bytes.
  `tests/tape/wall/member-stores.c` runs it.
- **Transparent unions again**: a const pointer for a transparent union's parameter none of whose members is a
  pointer to const is clang's error; and a function declared once with the union's parameter and once with its first
  member's type (the typedef's handle, which can't tell them apart: the declaration's own tokens say which it spelled,
  `tape_cc_transparent_spelling`) has that type's parameter alone, so its calls ask each pointer argument as a plain
  pointer's (`BUSTER_TAPE_CALL_PLAIN`, `tape_cc_plain_check`).
- **A null pointer an operation made, as an argument** (`-Wnon-literal-null-conversion`): each comma of a call marks
  in its operator's flags an argument that is a constant 0 an operation made (a bit for each of the first seven,
  one for the rest: wider past the seventh), and the call's conversion of each to a pointer parameter reads its bit
  as a cast's shape. A statement expression's 0 stays clang's `-Wint-conversion` error, under `-w` too.
- **Literal ranges** (`-Wliteral-range`): a cast's shape says it widened a float or a double
  (`BUSTER_TAPE_LAST_FROM_FLOAT`, `BUSTER_TAPE_LAST_FROM_DOUBLE`); `==` or `!=` of it with a constant its operand's
  type can't hold exactly, and a float or a double compared with a long double constant it can't hold, leave
  (`tape_cc_float_cast_compare`). Wider: a constant that is no literal.
- **Attributes in type names** (`-Wignored-attributes`): an attribute a type doesn't take (any but `noreturn`,
  `vector_size`, `may_alias` and `cdecl`) among a type name's specifiers or in its declarator
  (`int (__attribute__((x)) *)`) leaves where `-w` doesn't turn the warning off. The attribute's reader marks it as it
  reads the name (`BUSTER_TAPE_ATTR_DECLARATION`, in the same `or` as the action's own flag), and the type name tests
  its specifiers' and its declarator's marks (`tape_cc_type_name_attributes`): no token is read again, so where a
  window ends doesn't decide it. (Until #3820's fix the type name's tokens were read again from the window, and a
  window that ended inside the type name hid them.) A parameter's lists in the declarator are the parameter's
  declaration's, which no declarator's parameters' are looked at for: narrower, where clang warns of one
  (`noinline` on a parameter) in a type name as in a function's declaration.
- **`target("arch=...")`**: an always_inline function's `arch=` other than the `-march` processor is clang's error;
  the path doesn't compare processors, and any `arch=` leaves (wider).
- **Target features** (`err_builtin_needs_feature`, the AVX calling convention's error and `-Wpsabi`, an always_inline
  or flatten call's target check, `-Wignored-attributes`): a function's features are its `target("...")`
  attribute's, else the unit's, which the path asks the driver at its first need (`C_DIRECT_QUERY_TARGET_FEATURES`:
  the twelve the path's vector code and builtins use, and whether the unit's map is within or holds every other
  feature), so a unit with neither attribute nor vector pays nothing. A vector instruction whose encoding the
  function's features don't allow (VEX at 32 bytes without AVX, AVX2's integer forms without AVX2, EVEX without
  AVX512F, its byte and word forms without AVX512BW, `tape_v_needs`) and an x86 builtin whose own feature it lacks
  leave. A call where either function has a target attribute is looked at (`tape_cc_target_call`): an always_inline
  callee's or a flatten caller's features past the caller's leave, compared exactly by the driver's maps
  (`target_covers`, cached a pair at a time) unless both maps are the unit's, and a vector past 16 bytes passed or
  returned where either function lacks its convention's feature leaves (clang's error where one lacks it, `-Wpsabi`
  where both do). A target string the driver doesn't read is clang's warning: it leaves, but under `-w` the attribute
  is dropped as clang drops it. Declarations of one function whose strings differ leave.
- **Constant subscripts outside arrays** (#4109): before a constant subscript decays its array, `tape_cc_index`
  compares the index with the known bound, a test and a cold call (`tape_cc_bounds_check`) where it is past the end,
  in a static address and in a function's body alike. An index before the array's start or past its end leaves for
  the full pipeline's `-Warray-bounds` where the subscript is diagnosed (`tape_cc_diagnosed`); one past the end
  stays only as `&`'s operand through parentheses (`&a[3]`, `&(a)[3]`, `&m[2][0]`), as clang's rule has it, so
  `m[2]` of an `int m[2][2]` leaves. The array is the operand that has the array type (`4[a]`), and a record's array
  member and a nested array keep the same check. A brace's element whose subscript is its whole value, through `&`,
  `*`, casts and a conditional's second arm, stays (`{ a, &a[4] }`), as clang's CheckArrayAccess doesn't look into
  an initializer list (`check_common_brace_element`; `TapeCC.brace_base` marks the element's first operator).
  Incomplete and zero-length arrays, unevaluated operands, unselected constant arms and `-w` stay. Wider than clang,
  so that the path never misses one: a record's last array member, whose literal bound the path can't tell from a
  macro's, and a union's member of one element (clang's flexible array members' emulation), and a subscript that is
  a cast's or a condition's operand outside a brace leave, and the full pipeline decides. Pointer arithmetic that has
  lost the array's type isn't checked, as the full pipeline's isn't. A constant subscript of a pointer (or of an
  array decayed without a bound: incomplete, zero-length, a flexible member) leaves where the element after the
  indexed one ends past 64 bits of address (#4461): an overflow test beside the displacement's, and a cold call
  (`tape_cc_bounds_pointer`) that leaves a negative signed index and a 64-bit `~0` (which wraps) as clang does. Runtime fixtures in `tests/tape/static-address/`
  cover static addresses, function bodies and the packed members' addresses below, each refusal repeated at ordinary
  and single-token windows, both ways of running the front, and with `-w`; an accepted program holds the brace
  elements and conversions that stay. `tests/driver/warnings/default-warning/`'s
  `array-bounds-of-members-reversed-and-dereferenced-subscripts.c` compares the default `-c`'s complete diagnostics
  with clang's.
- **Address constants past 32 bits of offset** (`tests/checker/sources/0015.c`, `0019.c`): a constant expression's
  address of a symbol moved by an offset past 32 bits, in 64 bits and wrapping as clang's evaluator's, is
  `TAPE_VALUE_ADDR_WIDE`, its offset kept in `TapeCC.wide_offsets` (`tape_cc_wide_address`), and an address again
  where a sum comes back within 32 bits; its truth is 1 unless its symbol is weak. A static initializer takes it as
  an `R_X86_64_64` whose addend's high half the object's writer adds from a side list
  (`TapeCompiled.wide_relocs`), so the relocations' records and their hot path keep 32-bit addends. Wider: such an
  address moved by an offset within 32 bits, compared, subscripted, converted to an integer, or more than 64 of
  them at once or in a unit's initializers.
- **Unsequenced modifications** (`-Wunsequenced`, `c_tape_sequence.c`): each assignment, `++` and `--` adds one to
  `TapeCC.seq_mods`, and the shape bit `BUSTER_TAPE_LAST_MODIFIED` marks a value that is one. A full expression (an
  expression statement's, a condition's, a return's, a switch's, a local initializer's) compares the count at its end
  with its start, without a branch or a call where nothing can warn: one modification that is the expression's own
  value (`x = x + 1`, `i++`) never warns. Others are looked at again from the tokens, which the window keeps from the
  full expression's first one (`TapeCC.seq_start`, `tape_cc_refill`). First 64 tokens a step: the names modified, the
  names mentioned again (`vpconflictd` over their identifiers), and each token's depth in the brackets (a prefix sum);
  two accesses to a modified name are ordered where, at their common depth between them, there is a comma at depth 0
  or in grouping parentheses, or else no assignment and a `&&`, `||`, `?` or `:`, or where the second reads in the
  right operand of the first's assignment. The rest go to a small tree walked as clang's SequenceChecker walks it. On
  `sqlite3.c` 1,057 full expressions reach the first look, 229 pairs are looked at and none reaches the tree (+5.2 K
  instrumented counts, 0.02%). Wider: a constant first operand of `&&`, `||` or `?:`, a GNU conditional, `_Generic`'s
  associations, unreachable code, anything the tree's parser doesn't take.
- **Truths compared with constants**: a truth, as clang's `isKnownToHaveBooleanValue` has it (a comparison's, `&&`'s,
  `||`'s or `!`'s value, unary `+`, an assignment or a comma of one, `&`, `^` or `|` of two, a conditional whose arms
  are, through parentheses: `BUSTER_TAPE_LAST_TRUTH`), or a `_Bool`, compared with a constant that decides the
  comparison whatever the truth is: clang's `-Wtautological-constant-out-of-range-compare` for a constant neither 0
  nor 1, and its `-Wtautological-constant-compare` for `< 0`, `>= 0`, `<= 1` and `> 1`, where it is evaluated. The
  comparison's operand check (`tape_cc_operands_check`) tests for exactly one constant beside a truth; the cold
  `tape_cc_truth_compare` places the constant (below 0, 0, 1, above 1) in the comparison's type and asks a table of a
  bit per place for each operator. Wider: a 0 or a 1 a macro or an enumerator wrote, which clang lets be; a `_Bool`
  bit-field isn't looked at.
- **128-bit integers** (#3820): a constant past 64 bits is exact, an entry of two halves in the long double
  constants' pool (`BUSTER_TAPE_VALUE_WIDE_POOL`), folded with clang's questions (signed overflow, a left shift of a
  negative value, a signed shift past 128 bits and a sign: `tape_cc_wide_fold`), stored in records, arrays and static
  tables, and checked by the conversions (`-Wconstant-conversion` past 64 bits, `-Wint-conversion` with a pointer).
  Comparisons read both halves (`xor` and `or` for `==` and `!=`; `cmp` and `sbb` for the others), and a narrow
  operand compared with a constant its type doesn't hold leaves (`tape_cc_compare_wide_range`). A truth test ors the
  halves; `-x` and `~x` are `0 - x` and `~0 ^ x`, and a signed 64-bit operand's high half is its sign's copies.
  A conditional whose condition is a constant makes its arms' usual arithmetic conversions, the unselected one by its
  type alone (#4206), and a 128-bit arm beside one that isn't an integer leaves (wider). Pointer arithmetic takes a
  128-bit index narrowed to 64 bits (#4205).
- **128-bit integers across calls, and libgcc's operations** (#4246, `c_tape_i128.c`): a parameter, an argument and
  `va_arg` are a record's two INTEGER eightbytes (two registers while two are left, else 16 bytes of the stack aligned
  to 16, the register left staying for the arguments after it), a result comes back in rax:rdx, and a return puts it
  there. Division and remainder call `__divti3`, `__udivti3`, `__modti3` and `__umodti3`, and the conversions with
  `float`, `double` and `long double` `__floattisf` ... `__floatuntixf` and `__fixsfti` ... `__fixunsxfti`, as clang
  -O0 and the full pipeline do: the operands go to the frame, the general and vector registers the expression's values
  hold are saved to it around the call and loaded back after the result is stored, so no value moves. Constants fold
  (a division by a constant 0 and the least value by -1 leave as clang's questions; a conversion rounds once, as the
  helpers do, and a floating constant past the integer's range leaves). A shift by a count known at run time is
  `shld`/`shrd` and a shift by cl, then a test of the count's bit 6 and two `cmov`s; a narrower integer shifted by a
  128-bit count known at run time (`tape_cc_wide_shift_count`, before `tape_cc_binary_wide`) shifts by the count's low
  half in cl, the result the promoted left operand's type, as the full pipeline does: the count is made 64 bits in
  place, as a pointer's 128-bit index is. `++` and `--` of an object
  reached through registers, and its old value, are copies in the frame; a conditional's 128-bit arms are objects
  whose addresses join, the second converted to the type both make (a 128-bit second arm beside a narrower first one
  leaves). Leaves: a `switch` on a 128-bit value, a bit-field of a 128-bit type, a typed overflow builtin's runtime
  128-bit operand, and the typed stream (#4191) of a division or conversion.
  `tests/tape/selfhost/wide-values.c` runs (#4252), and `tests/tape/linked/wide-*.c` crosses each side with clang's
  at -O0 and -O2.
- **`__float128`** (#4246, `c_tape_f128.c`): the class `TAPE_CLASS_F128`, 16 bytes aligned to 16. A value is an object or
  a constant, as a long double's is; a constant is an entry of the 16-byte pool (`BUSTER_TAPE_VALUE_WIDE_POOL`, always,
  so its bytes are a 128-bit constant's halves for stores and static initializers), folded with the host's
  `__float128`, which rounds correctly as clang's folding does (not under FENV_ACCESS or strict exceptions). A
  parameter, an argument and a result travel in one vector register (xmm0-7, then 16 bytes of the stack aligned to
  16; a result in xmm0); `va_arg` reads the register save area's whole 16 bytes or the overflow area aligned to 16. The
  four operators, the six comparisons (the helper's int tested against 0: unordered operands make each false but
  `!=`), a truth (`__netf2` against 0) and the conversions with every arithmetic type are libgcc's helpers (`__addtf3`
  ... `__fixunstfti`), around the live registers' saves (`tape_cc_wide_save`); `-x` flips the sign byte of a copy.
  `++`, `--`, compound assignments, conditionals' arms and volatile reads are its objects' copies, as a 128-bit
  integer's. A record that holds one (SSE and SSEUP, which a record's merge doesn't have) still leaves as an argument,
  a parameter, a result and `va_arg`'s type (#4096's nine refusals), as do `%`, `~`, a `switch` on one and the typed
  stream's operations. GNU's `q` and `Q` constants (#4801, `TAPE_NUMBER_FLOAT128`; `c_check_control_input.c`'s
  limits) keep their spelling, as a long double's do, and are read by glibc's `strtof128` (`tape_cc_f128_literal`),
  correctly rounded as clang's APFloat reads them, as the full pipeline reads them; a magnitude that rounds to zero
  or to infinity is `-Wliteral-range`'s and leaves. A number of a type from long double on is
  `tape_cc_number_rare`'s: a `_Float16` constant (`f16`), a type the path doesn't have, leaves there (it used to be
  added as its double's bits, #4801).
- **Sections, constructors and destructors** (#4252, `tape_cc_placed`, `tape_cc_define_placed`,
  `tape_cc_placed_end`): `section("name")` places an object in a section of the object file
  (`tape_object_extra_section`, up to 15 a unit) as clang does: a name without a leading dot is `PROGBITS` (`A`
  for a const object, `WA` else), `.data.NAME` is `WA` and `.bss.NAME` `NOBITS`; another dotted name, an empty one,
  a const object holding an address, a section declared after its object's tentative definition, two kinds of
  objects in one section (const and not, zeros and data: clang's "section type conflict" where it is one, and a
  pointer whose own constness the path doesn't see shares with nothing) and a function's section other than
  `.rodata` leave. An array that its initializer completes is placed at its final alignment once its size is known,
  its relocations moved with it. `constructor` and `destructor`, with a priority from 0 to 65535 or without, write
  the function's address to `.init_array[.N]` or `.fini_array[.N]` at the unit's end, in the functions' order in
  `.text`; one on an object is `-Wignored-attributes`'. Every check is behind the attribute's own flag
  (`BUSTER_TAPE_ATTR_PLACED`) and `TapeCC.placed_count`, so a unit without one pays a test per declaration and
  per function. A section, the priorities, `no_builtin`, `format_arg`'s string parameters and `alloc_size`'s and
  `alloc_align`'s integer ones live in a unit's `TapeRareAttributes` record, made on first use, which a
  `TapeAttributes` names by its `rare` index, so `TapeAttributes` stays 44 bytes and `TapeSpec` 64 (as fields of their
  own they cost sqlite3.c's plain `-c` about 50,000 instructions; `TapeSpec` at 72 bytes, with the typedef's name
  `__builtin_dump_struct` reads, about 160,000, and the plain units assert its size); `constructor`, `destructor`, `no_builtin` and `weakref` are the attribute chain's last four
  actions, which one test takes (`tape_cc_attribute_last`). A unit past the table's 4,096 records leaves, and
  `tests/tape/selfhost/rare-records.c` fills all but six of them: `tape_test_rare_lane`'s lane of it and `placed.c`,
  in both orders, checks that each unit starts its own table. `tests/tape/selfhost/placed.c` runs, and
  `tests/tape/linked/structors-*.c` crosses a section both units name and both units' constructors and destructors
  with clang's objects. The named sections' headers follow the object's fixed ones, those #4251's options add
  included (the thread-local sections, the CET note, the patch table and its relocations), and their bytes follow
  those sections' (`tape_object_finish`). `test-tape`'s
  `tape_test_placed_options` compiles `tests/tape/selfhost/placed-options.c` under seven sets of those options, with a
  thread-local object and without: each named section has clang's type and flags and its relocations their own
  section, no two sections' bytes overlap, the options' sections and symbols are as asked and the program runs; a
  lane (`--lanes 1`) of it and `placed.c`, in both orders, gives each unit its object alone.
  `tests/tape/sections/writable.c` (#4245) is the writable non-dot cut's own fixture: tentative objects are
  zero-filled `PROGBITS` beside initialized and static ones, a pointer at another object of the same section has
  its relocations in a section of its own, and `tape_test_writable_sections` reads the object for each named
  section's type, flags, alignment and size, its relocations' aim, the tentative bytes' zeros and the symbols'
  sections, with four fewer sections in a unit that names none.
- **Functions aligned past 16 and no_builtin** (#4252): `aligned(N)` on a function places its code at a multiple
  of N up to a page (the gap is int3s, `.text`'s alignment the largest), but on an inline function that is neither
  static nor extern, whose body has a symbol of its own (it leaves). clang's `no_builtin` on a function's
  definition takes each name the driver has for a library builtin (`library_prototype`; without a driver, any), and
  the function's end looks at its code's relocations: a reference to an undefined library builtin leaves
  (`tape_cc_no_builtin_end`), since the path's library calls carry a builtin's meaning (its warnings, `noreturn`);
  a function that calls none, as `dataflow.c`'s does, is compiled as any. On a declaration that defines nothing
  (clang's error), an object, a string in pieces or a name clang doesn't know (`-Winvalid-no-builtin-names`) it
  leaves.
- **x86 builtins by the lowering's rows** (#4252, `c_tape_vector.c`): a name no declaration binds that clang's
  record and the full pipeline's table of rows know is bound for the rest of the unit (`tape_cc_x86_bind`, from
  `tape_cc_builtin_late` after every other builtin). Its call checks the arguments against clang's prototype
  (Builtins.def's encoding, `tape_cc_x86_prototype`), asks the driver for the row with the constants among them in
  the function's target (`CTapeRequest.x86_row`, `check_driver_tape_x86_row`: the records `check_x86_lower_rule`
  makes), places each operand in a register of its own and writes the records' code (`x86_code`): the instructions
  are the full pipeline's, and the path knows none of them. A function without AVX-512F and AVX512VL, a target
  string the driver doesn't read, an operand the row doesn't place and a row past the temporaries leave. A constant
  operand must be an integer constant expression (clang's "must be a constant integer"): the name's call scans its
  arguments' tokens (`tape_cc_ice_scan`, cold, the prefetch operands' list, an integer constant of any type, an
  enumerator's name, and `sizeof` or `_Alignof` with its operand in parentheses, whose tokens aren't evaluated; a
  comma inside brackets or braces separates no argument), so `((*p)++, 3)` leaves though its value is known, as a
  typedef's cast, a floating constant's cast and `sizeof` without parentheses do (wider than clang). The compiler's
  own `_mm_insert_epi32(first, (int)id, BUSTER_INTERN_PREFIX_BYTES / sizeof(IdentId))` (`c_intern.c`, in 15 of its
  units) is one (`tests/tape/selfhost/x86-immediates.c` runs by the driver). Vectors'
  operators and calls take the same rows (`x86_vector`), and a record that holds a vector passes as clang's
  X86_64ABIInfo classifies it (`tape_cc_vector_record`); to a variadic function a 16-byte one passes as to any, and
  `va_arg` fetches it from the save area's next 16-byte vector slot or the overflow area aligned to 16
  (`tape_cc_va_arg_vector`, #4252 part 16: `c_builtin_varargs_lower_test.c`'s `CBuiltinVaTestVector`; a wider one,
  which clang passes in memory there, leaves). `tests/tape/selfhost/va-vector.c` runs by the driver. Where clang may know every operand (constants, a compound
  literal's object, a const object an initializer clang knows set: `BUSTER_TAPE_VALUE_KNOWN`) a scalar read out of
  the result leaves, since clang folds it and may warn of it.
- **x86 builtins of one instruction** (#4252, `tape_cc_builtin_leaf`): the builtins that have no lowering row are
  written by hand, as clang's code computes them on any x86-64: `pause`, `lfence`, `mfence` and `sfence`; `stmxcsr`
  and `ldmxcsr` through a slot of the frame; `clflush` of the line at a pointer; `rdtsc` and `rdpmc` as `edx:eax` in
  one register; `lzcnt` and `tzcnt` as `bsr` or `bsf` with the width for 0 (clang's `llvm.ctlz` and `llvm.cttz`
  with a defined zero; where the intrinsic headers came first, `tzcnt` is the vector builtins' `TAPE_VB_TZCNT_*`).
  A count of a constant leaves, since clang folds it and may warn of the result (`-Wconstant-conversion`); `xgetbv`
  of a constant, as `_xgetbv` makes it, doesn't (the vector builtins' `TAPE_VB_XGETBV` in a function with XSAVE),
  since its result is the machine's. They are taken by their `__builtin_ia32_` names and `__rdtsc` without a declaration, and as
  the functions `xmmintrin.h` and `emmintrin.h` declare (`_mm_pause`, `_mm_lfence`, `_mm_mfence`, `_mm_sfence`,
  `_mm_getcsr`, `_mm_setcsr`, `_mm_clflush`, and `__rdtsc` from `ia32intrin.h`): clang's library builtins of the
  target, so a declaration of their type binds the name to the instruction (`tape_cc_leaf_declared`, behind a
  four-byte prefix test on a first declaration with external linkage) and makes no symbol. Until #4252 the path
  made a call of an undefined `_mm_pause` (a link's failure) and took a declaration of another type, which is
  clang's "conflicting types" and now leaves, as an object of such a name does; `_mm_prefetch`'s function, which
  its header's macro stands before, leaves where it is called. A discarded count is `-Wunused-value`, as clang's
  const builtins are. `tests/tape/selfhost/x86-leaves.c` runs them. `__builtin_ia32_monitorx` and
  `__builtin_ia32_mwaitx` (`tape_cc_builtin_mwaitx`: `mwaitxintrin.h`'s `_mm_monitorx` and `_mm_mwaitx`, which
  `lane.c`'s wait calls where the target has MWAITX, as `-march=native` has on the 9700X: 34 of the bootstrap's units
  there) take three arguments each, in a function whose features hold MWAITX (clang's error otherwise): `monitorx`
  the address in `rax`, the extensions in `ecx` and the hints in `edx`; `mwaitx` the extensions in `ecx`, the hints
  in `eax` and the timer in `ebx`, through `r11` and an exchange with `rbx` either side, since `rbx` may be a home.
  `tests/tape/selfhost/mwaitx.c` runs them where the machine has them.
- **A target's features past 16 bits** (#4252): a function's entry (`TapeCC.sym_targets`) keeps a target
  attribute's first 16 bits (`BUSTER_TAPE_TARGET_FEATURES`), below its always_inline and flatten marks; a builtin of
  a feature past them (MWAITX) and a redeclaration's comparison ask the driver again by the attribute's string
  (`tape_cc_target_answer`). Until then the whole answer went in the entry: F16C's bit, which `avx512f`'s target has,
  read as always_inline (a call of such a function leaves as one past its caller's), AVX512-BF16's as flatten, and two
  declarations of one target past the 16 bits compared unequal.
- **Over-aligned locals and labels** (#4252): a label or a case in the scope of a local aligned past 16 computes
  that local's address into its slot again (`tape_cc_aligned_labels`, 16 such locals in scope at once), since a
  jump to it may have passed the declaration. Before, a label after an initialized one left, and one after a local
  without an initializer was compiled with the slot unset: main's path wrote through whatever the slot held
  (SIGSEGV), `tests/tape/selfhost/overaligned-labels.c`'s shape. `sizeof` of such a local is a constant again.
- **128-bit conditionals and overflow builtins** (#4252, the overflow builtins' folds in `c_builtin.c`): a
  conditional with an `__int128` or `unsigned __int128` arm is an object on both paths, its 16 bytes' address in one
  register, as a `long double`'s (a register's or a constant's arm is put in a temporary first); the type is the usual
  arithmetic conversions'. An arm that isn't an integer leaves (wider: clang converts a floating one). A constant arm
  (part 15) marks the value (`BUSTER_TAPE_VALUE_WIDE_ARMS`, as the arms' summary can't hold a 128-bit constant), and
  `tape_cc_conversion_check` leaves where it is converted to anything but a 128-bit type, as an arm may change there
  (clang's `-Wconstant-conversion`); kept 128 bits wide, as the checker's quad and wide arithmetic keeps it, it takes
  the path. `__builtin_add_overflow`, `_sub_` and `_mul_` with a 128-bit operand
  or result convert each operand to the result's class (an integer whose values all fit it) in a slot of 16 bytes and
  run in fixed registers, every value spilled as for a call (`tape_cc_overflow_wide`, cold): adc or sbb and the
  overflow or carry; for a product, the magnitudes' unsigned product, which doesn't fit where both high halves are
  nonzero or a cross product's high half or the sum's carry is, and with its sign again for a signed one. Operands of
  both signednesses beside a 128-bit one and `_BitInt` operands, which need more than 128 bits, are
  `tape_cc_overflow_general`'s (part 16: `c_builtin_lower_test.c`'s matrix, in `main_unit_backend.c`): each operand as
  an `__int128` or `unsigned __int128` by its own signedness, the exact result in 192 bits (a sum's or difference's of
  the operands extended, a product's from the magnitudes' with their sign), which fits where the result's bits
  extended by its signedness are the 192 (a signed result's) or none past them is set (an unsigned one's). A typed
  builtin of a 128-bit operand leaves. `tests/tape/selfhost/wide-conditional.c`, `overflow-wide.c` and
  `overflow-matrix.c` run them at their edges.
- **A conditional's object result after a narrower first arm** (#4252, `tape_cc_arm_join_widened`, cold;
  `c_check_actions.c`'s `nan ? 0 : check_quad_host(...)`): where the result is an object (a `__float128`, a `long
  double` or a 128-bit integer) and the first arm is of a narrower arithmetic type, which waits in its own register, the
  second arm is converted to the result and its address goes into a general register, then a jump over; the first
  arm's jump lands past it, where the first arm is converted on its own path and its address goes into the same
  register (the first arm's own where that is a general one; a register no spill takes where it was an XMM one, else
  the unit leaves). `tests/tape/linked/object-arms-callee.c`, cross-linked with clang's, runs integer, float, double, constant and long double first
  arms, nested and under register pressure. A `__float128` beside a `long double`, and a floating arm beside a 128-bit
  integer, still leave.
- **The bootstrap's bit builtins** (#4252, `c_tape_builtins.c`, bound late): `__builtin_clrsb`, `l` and `ll` are
  `bsr((x ^ (x >> (w - 1))) << 1 | 1) ^ (w - 1)`, of a non-constant argument. The bootstrap's other builtins of this
  kind are #4253's: `__builtin_memset` (glibc's `CPU_ZERO`), `fma`, `fmaf`, `trunc` and `truncf` library builtins,
  calls of their function (`tests/tape/library-builtins/floating.c` runs the four by the driver), and
  `__builtin_frame_address(0)` the machine's, of a level that is an integer constant expression and outside a constant
  one. `tests/tape/selfhost/builtin-bits.c` runs the counts and the frame's address.
- **Functions in sections of their own** (#4252, part 6: `main.c`'s checker code, `tier1_frame.c`'s sort): a function's
  `section` attribute, or `#pragma clang section`'s text at its definition (the front's `TAPE_PRAGMA_SECTION`; a
  deferred body keeps the one at its definition), puts its code in that section. The code is made in `.text` and
  moved at the function's end (`tape_cc_function_move`): its bytes to the section's end at the function's alignment,
  its relocations (the last of `.text`'s) with them, its static calls (fixups) made relocations, its symbol the
  section's, its FDE's start the section's symbol (`TapeCompiled.moved`, `tape_elf_fde_rare`), and `.text` cut back.
  A call of a function the unit defined is no direct displacement in a function bound for a section, nor to one in
  another section (`TapeCC.direct_calls`); `.text`'s calls of a moved static function become relocations at the unit's
  end, and a code section's PC-relative references to its own static functions are resolved there, as an assembler
  resolves a local symbol's (`tape_object_resolve_moved`). File-scope assembly takes a code section's
  `.section NAME,"ax",@progbits`, `.text`, and `.p2align`, `.balign`, `.skip`, `.space` and `.zero` there
  (`tape_cc_file_asm`: `main.c`'s page alignment of `.text.buster_checker`). The pragma's objects' kinds but cleared,
  the pragma inside a function, any other file-scope assembly, a section an object names too, and a moved function
  with a label's address, under `-g`, the typed stream or patchable entries leave. The graph of unreached internal
  functions (#4590) takes its roots from the named sections' relocations too (#4802). `tests/tape/selfhost/function-sections.c`
  runs by the driver.
- **`preserve_most`** (#4252, part 4: `c_tape_base.c`'s and `c_tape_front.c`'s two functions): clang's convention,
  which keeps every general register but r11 and the result's. The attribute is a function's alone, given at its first
  declaration (a later one's alone is clang's error), and goes through the placed records (`tape_cc_placed`). A
  definition's prologue stores rax (but where the result is there), rcx, rdx, rsi, rdi and r8 to r10 to slots below
  the homes' saves (and the canary's), each return loads them before the homes' restores (`tape_cc_preserve_begin`,
  `_exit`), and its FDE says each is saved from the stores' end (`tape_elf_fde_preserved`: an advance and a
  `DW_CFA_offset` a register, up to 56 bytes). The frame's rarer parts, the protector's and these, are one test of a
  byte at a function's start, each return and its end (`TapeCC.frame_rare`). A direct call is System V's and needs
  nothing. Any other use of its designator leaves (the address's, a pointer's, `(*f)()`, `typeof`: clang keeps the
  convention in the function's type, the path doesn't), as do a variadic function, a result rdx, x87 or a 32- or
  64-byte vector holds, a musttail call in one, the attribute anywhere but a function's declaration, and a function in
  `.rodata` (clang puts its code there). `tests/tape/selfhost/preserve-most.c` runs by the driver; `tape_test_preserve_most`
  calls each of its functions from a probe that sets every general register, under the frame options (the protector,
  `-fcf-protection`, patchable entries), and reads each FDE's rules against the prologue's stores and each return's
  loads; `tests/tape/linked/preserve-most-*.c` cross clang's `-O2` callers, which keep values in the convention's
  registers, with the unwinder's walk through the frames.
- **`naked`** (#4252, part 14: `c_tape_debug_test.c`'s probes, `x86_semantics_test.c`'s harness): a function's alone,
  given at its first declaration, kept in the placed records as `preserve_most` is (the two together leave). Its code is
  its body's assembly alone, as clang's: the body must be asm statements alone (`tape_cc_naked_begin` reads its tokens
  to the closing brace), each operand an integer constant (`tape_cc_asm`: a register's is loaded or stored around the
  template, a global's memory through a register, and a parameter's memory is the frame's, which a naked function
  hasn't). Its prologue and the parameters' stores are made as any function's, and its first asm statement takes them
  back (`TapeCC.naked_rewind`) and refuses a parameter named anywhere in the body (`sizeof x` too: clang's error,
  `tape_cc_asm_naked_first`); at the epilogue's start (`tape_cc_naked_end`) the code must be the templates' bytes
  alone (`TapeCC.naked_bytes`), so that a body with no asm statement, main's `xor` and a long double's fldz at the end
  leave, and the function ends there. clang's `-fcf-protection` endbr64 and patchable entries' nops stay before it;
  the stack protector's checks aren't made (its bit cleared), and `-g` leaves. Its end reached is no `-Wreturn-type`,
  and its parameters are never `-Wunused-parameter`'s (the `-Wall` variant tracks none, `tape_wall_parameter`; the full
  pipeline's marks skip them too, `check_input_parameter_marks`), as clang's. Its FDE has no rule (`tape_elf_fde_rare`: clang's CFA is the
  CIE's `rsp + 8` throughout). The checks ride the frame's rarer parts' tests (`TapeCC.frame_rare`'s bit 4), so other
  functions pay nothing. `tests/tape/selfhost/naked.c` runs by the driver; `tape_test_naked` reads each function's size
  and FDE and runs it under the frame options.
- **`__builtin_nans` and `__builtin_nansl`** (#4252, part 16: `c_check_fp_actions_test.c`'s `__builtin_nansl("0x9")`,
  in `main_unit_checker.c`): folded as the quiet NaNs are, with the quiet bit clear and a zero payload the bit below
  it, as clang's. `__builtin_nansf` (#4252: `main_unit_check_builtins.c`'s payload table, `main_unit_backend.c`'s
  truncation samples) too: a float's constant is kept as the double that widens its bits as they are, and written by
  narrowing them back (`tape_imm_float`, where the value's class is a float's), not by the hardware's narrowing, which
  would quiet it; a conversion between float and double quiets a NaN, as clang's APFloat converts one
  (`tape_imm_quiet`; one to its own class keeps it). `tests/tape/selfhost/signaling-nans.c` and `float-snan.c` run by
  the driver.
- **A zero's initializer in a section of zeros** (#4252, part 16: lane.c's `BUSTER_START_DATA` objects in
  `.bss.buster_start`, `check_tier1_ready = 0` in `main_unit_checker.c`): an object placed in a `.bss.NAME` section
  (SHT_NOBITS) whose initializer is a zero alone (`0`, `{ 0 }` or `{ }`, `tape_cc_zero_initializer`) is defined as one
  without; any other initializer there leaves (a nonzero one is clang's error; `1 - 1`, which clang takes, too).
  `tests/tape/selfhost/zero-sections.c` runs by the driver.
- **Overflow builtins into narrower results and a `_Bool`** (#4252, part 16: `c_builtin_lower_test.c`'s oracle, in
  `main_unit_backend.c`, of `__int128` operands into every width): a generic builtin with a 128-bit operand and a
  narrower result, or any operands and a `_Bool` (clang's i1), is `tape_cc_overflow_wide`'s: the exact operation in 128
  bits of one signedness (unsigned where an operand is `unsigned __int128`, else signed, which holds every narrower
  operand exactly) into a slot, then `tape_cc_overflow_narrow_store`: the 128-bit overflow, or a value the result's
  width doesn't hold (a sign extension's compare, or the high half and the bits past the width), is the builtin's, and
  the low bits are stored (a `_Bool`'s lowest alone). An unsigned subtraction's borrow is a negative exact result, which
  a signed result may hold: its mask is the value's sign past 128 bits. `tests/tape/selfhost/overflow-narrow.c` runs by
  the driver (29,625 cases, each clang's).
- **An intrinsic header's function beside a block's floating-point pragma** (#4252, part 16: `tier0_test.c`'s,
  `ir_optimize_simd_test.c`'s and the other `FENV_ACCESS` oracles, in `main_unit_backend.c`): a header's function the
  front kept raw (`TAPE_RAW_FUNC`) is compiled at the unit's end in its definition's floating-point state, file scope's:
  the unit's first, 0, which only a file-scope pragma changes. A pragma at a block's start ends with its block, so
  only a file-scope one that changed the state (`TapeCC.fp_used`'s bit 2; bit 1 is any pragma's, as before) makes a
  later use leave; one at a block's start no longer does, and a use inside its block records state 0, not the block's.
  `tests/tape/selfhost/block-fenv-intrinsics.c` runs by the driver.
- **A record of long doubles alone as a result** (#4252, part 16: `tier0_x87_test.c`'s `Tier0TestX87Struct`, in
  `main_unit_backend.c`): a 16-byte record or union that is long doubles and nothing else (`BUSTER_TAPE_TYPE_X87`,
  passed in memory as before) comes back on the x87 stack, as the System V convention returns it: no hidden result
  pointer (`tape_cc_result_in_memory`), its first long double pushed at a return (and a zero where control reaches the
  function's end, as a long double's), and the caller's `fstp` of `st0` into the result's slot.
  `tests/tape/selfhost/x87-records.c` runs by the driver; a caller and a callee by clang and the path, each way, agree.
- **A static element's compound literal** (#4252, part 16: `c_check_program_vector_convert.c`'s tables of
  `BUSTER_CHECK_VECTOR_FORMS`, `((CheckVectorForms){ { ... } })`, in `main_unit_checker.c`): in a static initializer,
  an element of record type (or the whole object) whose initializer is a compound literal of that very type, named by
  a typedef, in parentheses or not (GNU's constant), is read as the element's braced list: `tape_cc_init_compound`
  reads the parentheses and the type, and the initializer's own walk takes the list as a braced sub-object's frame
  (`TapeInitFrame.literal`), whose `}` closes the parentheses too (`tape_cc_init_compound_close`; the path doesn't
  recurse). Only the shape's tokens are looked at before it is taken, so a cast under brace elision stays an
  expression; a literal of another type or of a tag's, an array's (clang's error), anything after the list but its
  parentheses, and a literal where the walk checks overrides (a designator went back, in a literal's list too)
  leave.
  `tests/tape/selfhost/static-compound.c` runs by the driver.
- **`__real__` and `__imag__`** (#4252, part 16: `c_check_complex.c`'s folds, in `main_unit_checker.c`,
  `main_unit_backend.c` and `c_checker_benchmark.c`): clang's unary operators, which the front's reserved keyword's
  token reaches (`TAPE_KW_RESERVED`, its identifier's spelling telling them from the others, which leave): of a complex
  value (always in memory, `c_tape_complex.c`), its part, an object of the part's type at the value's place, the
  imaginary half past the real part (`tape_cc_complex_part`); an lvalue where the value is one, and no object where it
  isn't. The part has the complex type's qualifiers, as clang's does (a const one's isn't assigned, a volatile one's
  is read and written as such); a real value's (clang's `__real__` of one is the value) leaves.
  `tests/tape/selfhost/complex-parts.c` runs by the driver.
- **GNU's imaginary constants** (#4252, part 16: `c_checker_driver_test.c`'s `ar + ai * 1.0i`, `1.0fi` and `1.0Li`, in
  `main_unit_checker.c`): a floating constant with an `i` or a `j`, in either case, last or before the type's suffix,
  is the front's `TAPE_NUMBER_IFLOAT`, `IDOUBLE` or `ILDOUBLE` (an imaginary long double's spelling kept as a long
  double's, `BUSTER_TAPE_NUMBER_SPELLED`, which the header records' replays rebase too). The path makes it a complex
  value of that real type in a frame temporary, a positive zero and the constant (`tape_cc_imaginary_literal`), and
  clang's componentwise sums and products with reals follow (`tape_cc_complex_binary`). Outside a function's code and
  in a constant expression it leaves (clang folds it there), and so do an imaginary integer (GNU's `_Complex int`), an
  imaginary `_Float16` or `__float128`, and with `-Wpedantic` (`-Wgnu-imaginary-constant`) the `-Wall` variant.
  `tests/tape/selfhost/imaginary.c` runs by the driver.
- **GNU case ranges** (#4252, part 16: `c_checker_driver_test.c`'s `case 0 ... 2:`, in `main_unit_checker.c`):
  `tape_cc_case_range` reads the high bound as a case's value is read and appends a case of each value past the low
  one at the case's place, so the dispatch (a table or compares) and the duplicates' check take them as a list of
  cases; an overlap is a duplicate, clang's error. The bounds compare as the promoted selector's type holds them (in
  an unsigned switch `-1 ... 1` is empty). A range of more than 64 values, an empty one (clang's warning; the full
  pipeline counts it for nothing), the stream's sink (one entry a case) and, with `-Wpedantic` (clang's
  `-Wc2y-extensions`), the `-Wall` variant leave. `tests/tape/selfhost/case-ranges.c` runs by the driver.
- **The intrinsic headers' narrowing conversions** (#4252, part 16: `c_check_program_batch.c`'s `_mm_cvtepi32_epi8`, in
  `main_unit_checker.c`): clang's headers write `__builtin_shufflevector(__builtin_convertvector(v, N), (N){0, ...},
  0, 1, ..., n - 1, ...)`, a conversion to a vector N of fewer than 16 bytes, which the path doesn't make, widened by a
  shuffle with N's zero. Where those tokens follow the conversion as the first argument of the shuffle
  (`tape_cc_vector_narrowing`: the zero spelled so, the first n selectors in order, every other one an element of the
  zero, 16 bytes in all), the full pipeline's row of the conversion makes the shuffle's vector: its instruction's
  register destination zeroes the bytes past the conversion's (with AVX-512F and VL; the baseline's sequences may not,
  and leave), and the shuffle takes the value (`TapeCC.vector_narrowed`). Any other shape leaves.
  `tests/tape/selfhost/narrowing.c` runs ten of them by the driver.
- **`__builtin_bitreverse8`, `16`, `32` and `64`** (#4252, part 16: `c_check_builtin_bits.c`'s wide folds, in
  `main_unit_checker.c`, `main_unit_backend.c` and `c_checker_benchmark.c`; `tape_cc_builtin_bitreverse`): the argument
  converted to the builtin's `unsigned char`, `short`, `int` or `long`, whose type the result has, as clang's. A
  constant's is a constant (a `_Static_assert`'s too); a value's is its bytes reversed (`bswap`, or `rol $8` of 16
  bits), then its nibbles, bit pairs and bits swapped by masks. A floating argument leaves (clang converts it).
  `tests/tape/selfhost/bitreverse.c` runs by the driver.
- **A naked function's operands of symbols** (#4252, part 16: `c_tape_debug_test.c`'s probe, `call %P0` of
  `"i"(tape_debug_probe)`): an `"i"` operand's address of a function or an object that clang addresses PC-relative (an
  internal or hidden one, or a function the unit has defined, not weak, outside `-fPIC`) is a symbol (`TAPE_ASM_SYMBOL`,
  `tape_asm_symbol`; an external object's address is the GOT's in the path's code). The template names it `buster_tape_symbol_` and the operand's number (`%c`,
  `%p` and `%P` bare, `%a` with `(%rip)`), and the assembler's PC-relative fields against that name
  (`c_tape_assemble`'s fixups of kind `BUSTER_C_TAPE_ASM_FIXUP_SYMBOL` or `_CALL`) become the object's: a reference to
  an internal function's start a call's fixup, which the unit's end resolves in place as clang's assembler resolves its
  local symbol's, and any other a relocation against the symbol (`R_X86_64_PLT32` for a call, `R_X86_64_PC32` else;
  `tape_asm_symbols`). Outside a naked function the full pipeline refuses such an operand (#1845), and so the path
  leaves; so it does for an external object (which it reaches through the GOT), an immediate's absolute relocation, a
  reference past an internal function's start, and the symbols clang refuses. `tests/tape/selfhost/asm-symbols.c` runs
  by the driver.
- **Names in templates** (#4252, part 16: `x86_semantics_test.c`'s trampoline in `main.c`, 187 strings and 11 KB of
  Intel syntax reading `used` statics as `[rip + name]` and defining `x86_semantics_test_return:`, which a later
  function's `leaq x86_semantics_test_return(%rip)` reads): a template's text is up to 16 KB of 256 strings
  (`BUSTER_TAPE_ASM_TEXT`, `_STRINGS`). `c_tape_assemble` reports the names the code reads and doesn't define
  (`BUSTER_C_TAPE_ASM_FIXUP_NAME` and `_CALL`, the names' bytes in `CTapeAsmCode.names`) and the local labels it defines
  (`CTapeAsmCode.labels`). Each label becomes a local symbol of no type in `.text` where it is (`tape_asm_labels`, as
  clang's assembler makes it); each name is a label an earlier template defined, or the unit's file-scope object or
  function of that name (`tape_asm_name_symbol`), referred to as an operand's symbol is (`tape_asm_symbols`; a label by a
  PC-relative relocation without the PLT, so that -S prints `jmp label`, `{disp32}` keeping its rel32, which clang's
  assembler resolves into the -c object's bytes). A name the
  unit doesn't declare, a later template's label, a label defined twice or of a declaration's name (clang's error), a
  global label and a template with labels taken from the cache leave or don't arise (a template with labels isn't
  cached). `tests/tape/selfhost/asm-names.c` runs by the driver.
- **`__builtin_dump_struct`** (#4252, part 16: `c_check_attested_test.c`'s census of `CheckInput`'s and
  `CheckInputReader`'s fields, in `main_unit_checker.c`; `c_tape_dump.c`): clang's lines (the record's name, `" {\n"`, a
  line a field with its indent, its type as its declaration spells it, its name, a bit-field's width and its value's
  format, nested records one level deeper, anonymous members' fields flattened, `"}\n"`), each a direct call of the
  printer with the rest of the arguments first, as the full pipeline's `c_check_program_dump.c` makes them. The record's
  pointer is evaluated once, as clang's is; the printer and the rest, which clang evaluates again for each call, once
  where that is the same (`tape_cc_dump_scan` at the call's `(`: a function's name or an unaddressed local's, a constant,
  an object's address, an unaddressed local's value or its element's address; `TapeCC.guard_addressed` is now reset at
  every function's start). A member's type is spelled by the typedef its specifiers named (`TapeSpec.named`, kept in the
  plain units' `TapeMember.pad`) over its declarator's pointers and arrays; a typedef's link to the typedef its
  specifiers named (a plain unit's typedef binding's `sym`) gives `size_t`'s `%zu` through `typedef size_t usize`. A
  floating member, an unnamed record, a member spelled by its enum's tag or of a function pointer's type, another
  argument, a printer that doesn't take clang's calls (`tape_dump_printer_takes`: a prototyped variadic function whose
  fixed parameters are the rest's types, a pointer to void's an object pointer or a null constant, then the format's
  pointer to char or void; `tests/checker/generic-builtins/0186.c` to `0189.c` are clang's errors), and the `-g` and
  stream variants leave. `tests/tape/selfhost/dump-struct.c` runs by the driver.
- **`_BitInt(N)`** (#4252, part 16: `c_builtin_test.c`'s overflow oracle, `T destination;` of each width from 1 to
  128 into which `__builtin_*_overflow` writes, in `main_unit_types.c`; `c_tape_bitint.c`): `_BitInt ( N )` with N an
  integer's constant from 1 to 128 (2 for a signed one), a type of its own (`TAPE_TYPE_BITINT`, `TapeType.bit_width`
  its N) of clang's layout (1, 2, 4 or 8 bytes aligned to their size to 64 bits, 16 aligned to 8 past them) and class
  `TAPE_CLASS_BITINT`, in no class set. `_BitInt` shares `__int128`'s keyword kind, the kinds' byte being full
  (`TapeCC.id_bitint` tells them apart, where the specifiers, the raw signatures' parser and `__PRETTY_FUNCTION__` read
  the kind). A value is its low N bits extended by its signedness, as clang keeps it: in a register to 64 bits, as 16
  bytes of the frame past them, made again where one is read, converted (`tape_cc_convert_bitint`, behind
  `tape_cc_convert_wide`: from and to the other integers, 128-bit ones too, and between widths) and stored
  (`tape_cc_bitint_store`). Objects, arrays, pointers' objects, records' members, typedefs, casts, `sizeof` and
  `_Alignof` take them; an overflow builtin's `_BitInt` result is `tape_cc_overflow_wide`'s narrower one
  (`tape_cc_overflow_bitint_store`), its exact 128 bits checked against N, an unsigned `_BitInt(128)` of signed operands
  by the operation's sign (`tape_cc_overflow_wide_code`'s `unsigned_result`). `==` and `!=` of one `_BitInt` type, or
  of one and an integer constant its type holds exactly, compare their values as 128-bit integers that hold them
  (`tape_cc_bitint_equality`: `c_check_builtin_bits_test.c`'s `x != 0`). Parameters, arguments, call results and
  returns pass a `_BitInt` as clang does: to 64 bits in a general register, past them in two (an `__int128`'s), or on
  the stack aligned to its own 8 bytes where they ran out (an `__int128` is aligned to 16 there), the bits past N
  unspecified, so each side makes the value again (`tape_cc_bitint_argument`, `_wide_place`, `_result`, `_return`;
  `tests/tape/linked/bitints-*.c` against clang -O0 and -O2 both ways). Other operators, conditions, conditionals,
  bit-fields and a static initializer leave, as does an operation of unsigned `__int128` operands into a signed one. Implicit conversions are checked as an integer's
  (`tape_cc_bitint_conversion_reason`: a constant against N, a const object's read and a conditional's constant arms
  leave as -Wconstant-conversion, but where the target holds every value of the source's type, a const `_BitInt`
  passed as its own type among them; a pointer's as -Wint-conversion), and a value of another type stored to a `_BitInt` of
  fewer than 8 bits leaves, but under -w, since a conditional's small arms carry no summary.
  `tests/tape/selfhost/bitint.c` and `bitint-calls.c` run by the driver.
- **The generic bit builtins** (#4252: `c_check_builtin_bits_test.c`'s host oracle in `main_unit_check_builtins.c`;
  `c_tape_stdbit.c`): `__builtin_popcountg`, `clzg` and `ctzg` (with and without their result for zero), `bitreverseg`,
  `bswapg`, `clzs`, `ctzs` and C23's 16 `__builtin_stdc_` ones, of the types clang takes: an unsigned integer, `_Bool`
  and unsigned `_BitInt`s to 128 bits (the stdc ones no `_Bool`), any integer for `bitreverseg` and `bswapg` (whose
  `_BitInt`s are of 1, 8 or a multiple of 16 bits), clzg's and ctzg's second argument promoting to int, a rotation's
  count of any integer type; an enumeration leaves. The operand's N bits are held zero-extended in a register, past 64
  bits in two (`TapeBits`), and each builtin is a few instructions over its highest set bit's index (bsr, -1 for
  zero), its lowest's (bsf) and its population (popcnt, or the path's count without it); bit_floor and bit_ceil set
  one bit (bts), 0 where bit_ceil's power overflows, as clang's code gives; bitreverseg and bswapg reverse 64 or 128
  bits and shift the rest out (`tape_cc_bits_in_bytes_reversed`, bitreverse's too). A rotation's count is its
  mathematical remainder modulo N (a negative count rotates the other way, as clang's NormalizeRotateAmount), by a
  mask for a power of two and div otherwise (a 128-bit count's halves' remainders joined), and the rotation is
  `(x << m) | (x >> (N - m))` within N bits. A call of constants of 64 bits or fewer folds as clang's evaluator does;
  a wider constant, a value in a constant expression and a zero clang leaves undefined (clzg and ctzg without their
  second argument, clzs, ctzs) leave. The arguments are evaluated once, as the full pipeline evaluates them (clang's
  code evaluates bitreverseg's and bswapg's twice). `tests/tape/selfhost/stdbit.c` and `stdbit-folds.c` run by the
  driver.
- **A pointer object's compare-exchange** (#4252, part 15: `c_check_wide.c`'s region, in `main_unit_checker.c`,
  `main_unit_backend.c` and `c_checker_benchmark.c`): `__atomic_compare_exchange_n` takes a pointer object as an
  8-byte integer's (`tape_cc_atomic_object`'s `wide_ok`), its expected object and its new value of the object's very
  type; any other (a null constant, another pointer, a pointer to a more qualified type) leaves for the full pipeline's
  conversions, which judge them as clang does. The other atomic builtins' pointer objects are as before (loads and
  stores take them; arithmetic, bitwise and exchange builtins leave). `tests/tape/atomic-compare-exchange/pointer-object.c`
  runs by the driver.
- **The bootstrap's swaps, hints and streams** (#4252, part 5): `__builtin_bswap16`, `32` and `64` of an integer
  constant are a constant (an integer constant expression's too: `main_unit_types.c`'s `_Static_assert`s), its argument
  first converted to the swap's unsigned width. `__builtin_unpredictable` (bound late, `tape_cc_builtin_unpredictable`)
  is clang's const `long` function of one arithmetic value, its value in a register: clang never evaluates it, so a
  constant expression of it (`_Static_assert`, a static initializer) leaves, as do a pointer's (`-Wint-conversion`'s
  error) and another count of arguments; its unused value is `-Wunused-value`'s. `__builtin_nontemporal_store`
  (`tape_cc_builtin_nontemporal`, the headers' `_mm512_stream_si512`, `_pd` and `_ps`) of a 64-byte vector through a
  pointer to its type aligned to 64 is `vmovntdq`, `vmovntpd` or `vmovntps` by the element, with AVX-512F; a scalar's, a
  16- or 32-byte vector's, an unaligned or qualified pointee's and clang's errors leave. An x86 builtin's immediate
  cast to an enum tag, to a typedef of an enumerated type or of an integer is an integer constant expression
  (`tape_cc_ice_scan`); a cast through a pointer isn't. `-Wformat`'s `*` width or precision may be an `unsigned int`,
  as clang's check takes it. `tape_test_target_features` runs each, and each refusal. Part 7: `__builtin_clz`, `clzll`,
  `ctz` and `ctzll` of a nonzero constant are constants too (a zero's isn't to clang, and stays code), and
  `__builtin_elementwise_abs` (one operand), `_add_sat` and `_sub_sat` (two) of integer vectors take the full pipeline's
  rows as `_max` does (`tape_cc_builtin_elementwise`: the headers' `_mm512_abs_epi32`, `_mm512_adds_epi16`,
  `_mm512_subs_epu8`); floating elements leave.
- **`__builtin_cpu_supports`** (#4252, `tape_cc_builtin_cpu_supports`; `c_tape_test.c`'s check of the host's popcnt):
  string literals without a prefix, adjacent or in parentheses, naming a feature of `c_builtin_cpu.inc` are a bool:
  the model's word
  ANDed with the feature's bit and compared with it, word 0 at `__cpu_model + 12` and the others `__cpu_features2`'s,
  each reached directly (`R_X86_64_PC32`, as clang's `dso_local` runtime variables and the full pipeline's are). The
  two symbols are made at their first use, as the 128-bit division's helpers are, no name of the unit's. Clang tests
  the argument's spelling, not its value: the call's tokens are read as it opens (`tape_cc_literal_scan`, in the
  operand loop's one cold call beside the machine's and the rows' constant scans, `tape_cc_builtin_open_scan`), so that `*&"popcnt"`, `(&"popcnt")[0]` or a statement expression's literal, the
  literal's array to the path, leave as clang's errors do, as do `__func__`, a call in a constant expression and a
  name clang doesn't know (its warning of no option). A prefix's literal is another type's (`L"popcnt"` clang's error,
  C23's `u8"popcnt"` its `-Wpointer-sign`, which the path's `u8` literal, plain chars, can't say), and leaves; clang's
  other spellings (`__extension__`'s, `_Generic`'s, a name in parentheses, C17's `u8`) leave too.
  `tape_test_cpu_supports` runs a unit of a feature in each word over models the test sets: the in-process loader
  places `__cpu_model` and `__cpu_features2` past the object's sections (`tape_test_model_place`).
- **`__builtin_elementwise_max`, `_min`, `_clzg` and `_popcount`** (#4252, `tape_cc_builtin_elementwise`; the
  intrinsic headers' `_mm_max_epu8`, `_mm512_min_epi8`, `_mm512_lzcnt_epi64`, `_mm512_popcnt_epi64`): vectors of
  integers of one type (unqualified), two of max's and min's, one or two of clzg's, one of popcount's, take the full
  pipeline's row of the builtin (`C_TAPE_X86_ELEMENTWISE`, the builtin and its count of operands in `CTapeX86Vector`:
  `check_vector_elementwise_shape_row`'s EVEX form, since the path runs rows with AVX-512F and AVX512VL alone), bytes
  and words with AVX-512BW, leading zero counts with AVX512CD, population counts with AVX512VPOPCNTDQ (of bytes and
  words AVX512BITALG). A row that takes constants besides its operands (clzg's of bytes and words) leaves, as do a
  scalar's, floating elements' (clang's `llvm.maxnum`) and vectors of two types (clang's error). `_fshl` and `_fshr`
  (the funnel shifts the headers' `_mm512_rolv_epi32` and `_mm512_rorv_epi32` are, the vector twice and the counts)
  take three operands and the rows' VPSHLDV and VPSHRDV, with AVX512VBMI2; bytes (the rows want XOP), a scalar's and
  two operands (clang's error) leave. The program cases have no driver, so `tests/tape/selfhost/elementwise-extremes.c`,
  `elementwise-clzg.c`, `elementwise-popcount.c` and `elementwise-funnel.c` (their `run` with the features as its
  target) run as the driver compiles them for x86-64-v4 (`tape_test_driver_programs`).
- **`__builtin_reduce_add`, `_mul`, `_and`, `_or`, `_xor`, `_min` and `_max`** (#4252, `tape_cc_builtin_reduce`;
  the intrinsic headers' `_mm512_reduce_or_epi64`): one vector of integers takes the full pipeline's rows of the
  reduction (`C_TAPE_X86_REDUCE`, `check_vector_reduce_shape_rows`, the row asked in `CTapeX86Vector.row`): halvings
  combined by the operation down to the element and its move to a general register, in one row or, where a row's
  eight records aren't enough (more than 8 lanes, a product of bytes widened first), two, whose first gives the second
  its vector of the bytes left. The value is
  the element's type, by `tape_cc_row_run`'s conversion from the row's class. Bytes and words need AVX-512BW, products
  of quadwords AVX-512DQ; floating elements (the rows' refusal), a constant expression and an operand clang may know
  (it folds the call and may warn of the scalar) leave, as do clang's errors. `tests/tape/selfhost/reduce.c` runs
  each operation of each element's width and sign at 16, 32 and 64 bytes, every lane once the one set (or, xor) or
  the one short of all ones (and) (`tape_test_driver_programs`).
- **`__builtin_convertvector`** (#4252, `tape_cc_vector_convert`; the intrinsic headers' `_mm256_cvtepu8_epi16`,
  `_mm512_cvtepi32_ps`): a keyword (`TAPE_KW_CONVERTVECTOR`) whose frame, as `va_arg`'s, the comma closes, the type
  read in `tape_cc_special`. A vector to a vector type of its count of elements: between elements of one size and
  kind a copy, known where the operand is; any other the full pipeline's row of the pair (`C_TAPE_X86_CONVERT`,
  `check_vector_convert_shape_row`), bytes to words with AVX-512BW, 64-bit integers to and from floating elements
  with AVX-512DQ. A shuffle's first elements, fewer than 16 bytes, which no vector of the path holds, are converted in
  place as the full pipeline fuses the pair (`check_lower_vector_builtin`): the shuffle, its frame on top the
  conversion's and its selectors 0 to n - 1, leaves a copy of a (no object) and the count, the copy's slot and type in
  the frame, and the conversion takes the copy's first elements (`CTapeX86Vector.converted_bytes`) where nothing else
  took it. A scalar, two counts, a constant expression (`sizeof`'s operand in one too), an operation on the copy and
  the shuffle in parentheses leave; an unused conversion is a value without an effect, which the full pipeline decides.
  `tests/tape/selfhost/convertvector.c` runs by the driver, its first elements' conversions written as the headers'
  inline functions, which bind the vector builtins.
- **Precedence in types' constants** (enumerators' values, array sizes): the types' evaluator keeps the operator that
  made each value (0 through parentheses) and asks `tape_const_precedence`: one comparison inside `&`, `^` or `|`,
  `&&` inside `||`, `&` or `^` inside `|`, `&` inside `^`, `+` or `-` inside a shift, `!` on a comparison's left.
- **Type names in types' constants**: `sizeof` and `_Alignof` there read a function pointer's type name (parameters
  of plain specifiers with stars and qualifiers, `...`, `()` and `(void)`; `void` beside other parameters leaves, as the
  full pipeline refuses it) and arrays of literal bounds, or a pointer to them (`tape_cc_simple_function_pointer`,
  `tape_cc_simple_arrays`, both cold). A zero bound, more than eight bounds or sixteen parameters leave.
- **C99 inline definitions** (`inline` without static or extern, its name declared nowhere else at file scope without
  `inline`): the body is compiled and checked under a local symbol of the function's name that nothing calls, and the
  name stays undefined, its references another unit's definition, as clang's are (`tape_cc_inline_definition`, cold).
  An `always_inline` one's calls reach the body (`tape_cc_always_inline_callee`, #4700): clang inlines them at `-O0`
  too, so its object refers to no other unit's definition; the name's address stays the external one's, as clang's.
  The name's symbol is marked until the unit's end. Leaving: a name declared before its inline definition (but where
  each of those declarations was a file-scope function's with `inline` and no storage class, #4252: the compiler's
  own units declare their modules' entry points so, `BUSTER_ELSEWHERE`), a later
  file-scope declaration that makes the definition external, a modifiable static object in the body
  (`-Wstatic-local-in-inline`; a pointer's own const isn't told from its target's), a weak one (clang emits it) and a
  unit with an alias. GNU's rules (`-fgnu89-inline`, gnu89) keep a unit off the path before it starts.
- **Enums declared before their definitions** (`typedef enum E E;` and then `enum E { ... }`, at file scope): the tag
  names a placeholder of a class the path refuses wherever a type's class matters, so an object, a member or sizeof of
  it before the definition leaves, as clang's incomplete type is an error there, and a pointer to it stays a pointer to
  the placeholder (`tape_cc_enum_forward`, cold). The definition gives the file-scope typedefs of the placeholder the
  enum's type, and with `-g` their entries the enum's (`tape_cc_enum_complete`). A block's definition of such a tag
  leaves.
- **Packed members' addresses** (`-Waddress-of-packed-member`): a member with its own packed attribute is laid out at
  alignment 1, or its aligned attribute's. A packed record's members, and such a member, have in the lookup's slot a
  packed view of their type where it is a scalar that wants more alignment: a copy of the type, of the same class, size
  and alignment, under a handle of its own (`tape_cc_packed_view`, cold); the record's own members keep the type. A
  member access finds them as any other, at no cost, and `&` of one is a pointer to the copy, which no pointer of the
  type is compatible with: stored as an `int*`, passed or returned, it leaves as clang's warning does, while a cast to
  an integer or to a pointer to bytes or void, or a conversion to `void*`, which clang takes as said on purpose,
  doesn't. A record packed after its body gives its members' slots their views; one with an anonymous member leaves, as
  does a packed bit-field member. The rest is `tape_cc_address_packed`'s (#4109), all cold and asked only once the
  unit has a packed record (`TapeCC.packed_records`): a member access of a packed record's member that wants more
  alignment marks the value (`TapeCC.misaligned`, through its own members: `s.in.x`, `p->in.x`, `t.s.in`), and `&`
  of the marked value leaves where it is a record, an array or a pointer, and otherwise is a pointer to its type's
  packed view whose shape (`BUSTER_TAPE_LAST_PACKED`) makes every operator leave (a comparison, arithmetic, `*`, a
  subscript, sizeof, `&&`, a conditional's condition or arm, a comma's left operand) but a cast to an integer or to a
  pointer to a type of alignment 1 or an incomplete one; a variadic call's argument that is such a pointer leaves, and
  so does a builtin's, after the builtin's own refusals (`tape_cc_packed_builtin`): `__builtin_constant_p` and the
  atomic builtins check their own arguments' types, so no parameter's type converts the pointer (an atomic one has
  left already for its object's alignment, `tape_cc_atomic_operand`). Wider than clang: a record's, an array's or a
  pointer's address converted to `void*` or bytes, a conditional whose other arm is `void*`, and a builtin's argument
  that a prototype converts (`__builtin_prefetch`'s `const void *`). Under `-w` there are no views: the warning is off,
  and the incompatible pointer they make would be an error `-w` keeps (the RAD Debugger's PE headers take such
  addresses).
- **Atomic alignment** (#4304): an atomic leaves for the full pipeline, with warnings enabled or under `-w`, where
  clang would judge its operand underaligned (its `-Watomic-alignment` warning and `__atomic_*` libcall). Members
  are judged per operand: `tape_cc_member` counts accesses whose record alignment, lowered by the member offset's
  lowest bit, is below the member type's own (packed records and members, `#pragma pack`), and an atomic builtin
  whose arguments made such an access since its name was read leaves (`tape_cc_atomic_operand`; the count since
  then is kept in the builtin's unused register bytes). A pointer that merely holds such an address is aligned to
  clang as well, so it stays. A reduced-alignment typedef's type is a view with its alignment (the next item), but
  its annotation is still judged by scope, where the typedef is declared (`tape_cc_atomic_alignment`): a file-scope one
  below the widest atomic used sends the unit away, also for an annotation after the atomic; one inside a function,
  such as xxHash's block typedefs for unaligned reads, reaches only that function's later atomics. `_Alignas`
  cannot lower an alignment and is not counted. Units with packed records or such block typedefs elsewhere, as the
  RAD Debugger's unity builds are, keep their aligned atomics on the path
  (`tests/tape/atomic-alignment/pack-elsewhere.c`, `unaligned-read-elsewhere.c`), as do byte atomics in packed
  records. The full pipeline owns precise alignment checks and its existing refusal of operations that would need
  libatomic. An atomic builtin's object argument cast to a wider or more aligned pointee (`(long *)&i`) counts as an
  underaligned access for it (#4377). A void pointer's, a qualifier's or a typedef's retyping counts nothing, nor do
  casts of a compare-exchange's expected and desired pointers, which clang doesn't judge. A record's object isn't
  judged either: the path doesn't carry the alignment of the container a member's address came from, as the RAD
  Debugger's lnk.c compare-exchanges a union in an `AlignType(16)` list as `__int128`
  (`tests/tape/atomic-alignment/cas16-aligned-list.c`), so there it is narrower than clang's warning, as before
  #4377. The value-taking atomic builtins take
  the path only for an integer object and an integer value: a pointer object leaves, and so does a store of a
  non-integer. A pointer object's store takes the path only for a pointer value, converted to the object's type by
  the assignment's checks: an incompatible pointer is clang's diagnostic and leaves (#4377, `tests/tape/atomic-typing/`).
- **Aligned typedefs below their types' alignment** (#4329): `aligned(N)` on a typedef lowers the alignment for the
  typedef's name, as clang does (on a declaration only `packed` lowers it): xxHash's unaligned-read typedefs and the
  intrinsics headers' `__m128_u` family. The name is given a view of its type (`tape_cc_aligned_view`, cold): a copy
  of a scalar, a vector or a complete record, of the same kind, class, size and members, with the smaller alignment,
  marked `BUSTER_TAPE_MARK_ALIGNED_VIEW`, its `inner` the original (an array of views is marked too). `_Alignof`,
  member offsets and record sizes follow the view; loads and stores go by the class, and every access the path makes
  is unaligned already (plain moves, `movdqu`/`vmovdqu`). `tape_cc_types_compatible` takes a scalar's view as the
  scalar, so `&` of one stores into a pointer of the scalar's type. What clang still takes from the original type
  (`tape_cc_view_natural_align`): an object's alignment (a global `u g;` of an `aligned(1)` `unsigned long long` is
  8-aligned) and a record's ABI class, which is memory's where such a member is off its original type's alignment
  (`struct { char c; u v; }` is passed in memory, `struct { u v; char c; }` in two registers). `printf`'s format check
  reads a view as its scalar, and a vector of a view's elements is a vector of the scalar. With `-g`, a scalar's view
  is spelled by the declarator's type; neither the path nor the full pipeline writes `DW_AT_alignment`, which clang
  gives the typedef and the member. A pointer's typedef (its type has no entry to copy), an enum's, a bit-field of a
  view's type (clang places it by the view's alignment) and a file-scope typedef named again with another alignment
  leave (`tests/tape/aligned-typedef/`). Raising a view's alignment again is the over-aligned typedef's refusal.
- **Bit-field access units** (#4279): an ordinary member, a zero-width separator or the record's end closes a
  contiguous run. `tape_cc_bitfield_units` gives runs of up to eight bytes one rounded storage unit, bounded by the
  next member or the record's end; longer runs keep each field's existing unit clipped to those bounds. A union's
  bit-fields each have their own unit. The access's byte and bit offsets change together, preserving the field's
  absolute position and the record's layout and ABI. Unnamed nonzero fields contribute to the bounds.
  An explicitly qualified bit-field keeps the declared qualifiers on its storage view.
  A unit of 3 or 5 to 7 bytes uses `TapeType.count` and disjoint 1-, 2- and 4-byte loads and stores
  (`tape_cc_bitfield_span_load`), so no byte is accessed twice and no neighboring ordinary member is accessed;
  a static initializer writes those same bytes. This fixes neighboring-member accesses; matching every Clang
  access choice within a longer bit-field run is outside this change.
- **Names declared twice in one scope** (clang's redefinition): an automatic object declared where its name is a local
  already (one test of the binding's kind, which is rarely a local's) is one of the same scope where its slot came after
  the innermost control's start, or where that control is the function's, whose body's outermost block holds the
  parameters too (`tape_cc_local_again`, cold). A parameter whose name a parameter before it took leaves the same way.
  A static's, a typedef's, an enumerator's and an automatic object's name its block bound already as another kind
  leave too (`tape_cc_block_again`, #4713, under Strictness). Narrower: a prototype's parameters named twice, and an
  extern's or an overaligned local's name again.
- **Enums' own types**: each enum's type is a copy of its integer type, and its enumerators' type a copy of int's, in
  the types' table's top `BUSTER_TAPE_ENUM_TYPES` entries (`tape_cc_enum_type_new`, cold; `tape_cc_enum_definition`
  out of `tape_cc_specifiers`), so that a handle from `BUSTER_TAPE_ENUM_HANDLE` up is an enum's with one compare. The
  other types stop below `BUSTER_TAPE_ENUM_FIRST`, a constant: against the table's size less the enums' it cost 107 K
  instructions on `sqlite3.c`. Every operation goes by the class, as on the integer
  type, and the objects are the same. An enum is compatible with its integer type (pointers, `_Generic`'s
  associations, redeclarations), no two enums are, and a typedef named again must name the same enum.
- **Enums' warnings** (`-Wenum-compare`, `-Wimplicit-enum-enum-cast`, `-Wswitch`), on the enums' handles:
  - An enum's entry and its enumerators' keep its tag, or the first typedef's of an enum without one (clang's name
    for linkage), and the enumerators' entry is the enum's identity. Only named enums take part in the first two.
  - A comparison's operands are both enums' where the `and` of their handles has `BUSTER_TAPE_ENUM_BITS`: one test in
    `tape_cc_binary`'s integer comparison, where they are read (a bit-field's too), and one where both are constants.
  - An assignment, an initializer, an argument and a return whose target's handle is an enum's look at the value's
    enum (`tape_cc_enum_conversion`, cold), inside the branch `BUSTER_TAPE_POINTERS_DIFFER` takes where the types
    differ (`BUSTER_TAPE_ENUMS_DIFFER`). A store to an enum's bit-field does too.
  - A conditional's integer result keeps an enum arm's handle where its class is the result's, as clang looks at
    each arm's conversion (`c ? B1 : 0`). Arms of two named enums leave, wider than clang.
  - A bit-field of an enum's type reads as a view of the enum with the promoted type's class, made once a field.
  - Each enum's enumerators' values are kept together (TapeCC.enum_values). A switch on an enum's object (not on an
    enumerator, which is an int) checks its cases at its end: a case no enumerator has, and without a default an
    enumerator no case has. Sixteen or more cases over a range under sixteen times their count mark a byte table in
    the case array's unused tail. Other switches (#4219) sort rather than search: the enumerators' values by an LSD
    radix pass for each byte in which they differ (`tape_cc_sort_keys`), their aliases dropped by a compare of each
    block of eight with itself shifted one lane and a compress (`tape_cc_sorted_repeats`), then those U values sorted
    again with the cases'. A case with an enumerator is an adjacent equal pair: every case has one where there are as
    many pairs as cases, and every enumerator a case where there are also U. A switch of N sparse values does work
    linear in N for each varying byte, where searching each list did N × (N + 1) compares.
  - Each leaves but under `-w`.
- **Pointers compared with integers** (`-Wpointer-integer-compare` and its ordered form): in
  `tape_cc_binary_pointer`'s comparison, each test where the code already tells the operands apart. An integer on the
  left is in its own branch; a constant on the right is looked at where its compare is made, past the null constant's
  `test` (or behind `b->imm != 0` against an object). Not a variable on the right: with it the checks cost 37.6 K
  instructions on `sqlite3.c`. Pointers of distinct types (`-Wcompare-distinct-pointer-types`, #4331) are tested too,
  but only where their two type handles differ, in a cold check. The change's whole count on `sqlite3.c` moved from
  22,165,133 to 22,189,964 instructions (+0.112%, inside the half percent, so no statement is stated).
- **A pointer cast to a smaller integer** (`-Wpointer-to-int-cast`): one test of the cast's source class, in the cast's
  reduction (14 K instructions on `sqlite3.c`), which a static initializer's constant cast reaches too.
- **Absolute value functions** (`-Wabsolute-value`): abs, labs, llabs, fabs, fabsf and fabsl, by their names when
  `tape_cc_call_ask` first sees an external symbol (`BUSTER_TAPE_CALL_ABS`), ride the format check's mark: an
  argument of an unsigned type (`_Bool`, an unsigned char), of the other kind, or wider than the parameter, leaves.
  Only a name that is a library builtin of the unit is marked (the driver's `BUSTER_C_TAPE_LIBRARY_BUILTIN`, from
  `pp_library_builtin`): under `-fno-builtin` or `-fno-builtin-abs` clang doesn't warn, and the path takes such
  commands (#4251), whose library marks (const, pure, noreturn, a `printf`'s format) the same answer drops.
  The fortify and zero-size `memset` checks ask that answer too (the `sizeof`-pointer-memaccess check clang
  gives by the name under the options too, measured); an explicit
  `__builtin_X`'s marks (`C_TAPE_QUERY_LIBRARY_FUNCTION_MARKS_EXPLICIT`) ignore the no-builtin options, as
  clang's explicit builtin does, so its warnings still leave the unit under them (#4251).
  A marked call of fabs, fabsf or fabsl, prototyped as the library's, is no call (#4732,
  `tape_cc_absolute_inline`): its argument converted to the parameter's type, its sign cleared (`__builtin_fabs`'s
  code; x87's `fabs` for fabsl), as clang -O0 has it, so the object needs no libm. `-fno-builtin` keeps the call.
- **A statement expression's value** is no literal (`TapeCC.last` takes the cast's mark at its end): its 0 made a
  pointer leaves, as clang's `-Wint-conversion` error.
- **Not placed:** a comma's value as an object (`&(f(), x)`, `(f(), x) = 1`). Each placement measured on the
  expression engine made it slower: a frame kind of its own and the next token's kind at every close, +131 K
  instructions on `sqlite3.c`; a cold call at a parenthesis's first comma, +1 M (the engine's registers).
- **Non-literal null pointer constants** (`-Wnon-literal-null-conversion`): a 0 that an operation made (`1 - 1`, a
  cast's), made a pointer at an assignment, an initializer or a return, whose shape (TapeCC.last) the conversion's
  suspect test already reads. An argument's shape isn't kept, nor an enumerator's: narrower.
- **Dangling else** (`-Wdangling-else`): an else taken by an if whose parent control, without braces between them, is an
  if, a while or a for (one test of the parent's kind where an else attaches) marks the if it belongs to
  (`tape_cc_dangling_else`, cold); that if closing without an else of its own leaves the unit. musl's `fork.c` is
  one; musl's units now read no difference.
- **Floating comparisons**: a float compared for equality with a double constant a float can't hold exactly
  (`-Wliteral-range`, in the floating operators' own path; a float made a double by a cast isn't seen).
- **Sizes clang questions**, at sizeof's reduce: of a parameter declared as an array (`-Wsizeof-array-argument`; the
  declarator marks such a definition's parameters, and their bindings get `BUSTER_TAPE_LOCAL_ARRAY_PARAM` only where
  one has it), and of a pointer object as a memory function's length beside the same object as its pointer
  (`-Wsizeof-pointer-memaccess`: `tape_cc_sizeof_pointer`, cold, finds the call's frame and its arguments, which
  wait unevaluated on the value stack; wider where the sizeof is only part of the length).

**Under `-w`** the full pipeline prints no warning, so a check of a warning alone must not leave the unit there. These
checks ask (`tape_cc_bail_warning`, which reads `CTapeRequest.quiet`): a statement's value without an effect, a
comma's left operand without one, an object compared with itself (the RAD Debugger's units have hundreds of each), an
assignment or a parenthesized equality as a condition, a dangling else, a string literal added to or compared, an
address, an array or a function compared with null (musl's units have these), an initializer that overrides an
earlier one's sub-object where the path writes clang's object ([below](#initializer-overrides-under--w-4203-4218)),
and #4383's warnings: a static, variadic or one-parameter `main` and a variable named `main` (`-Wmain`), and a
library function's declaration that its builtin rejects or whose row names a `FILE` the unit hasn't declared (an object
of a library function's name is clang's error, and leaves under `-w` too, as does an object whose row the path doesn't
read). Every other check leaves the unit with `-w` as without it.
That is right for an error and wider for a warning. A check moves to the same gate once its reason holds no error: a
pointer's conversion holds `-Wpointer-sign` beside `-Wincompatible-pointer-types`, which is an error by default and
which `-w` keeps. The differential above compiles without `-w` and says nothing of this; `test-tape`'s program and
its three refusals without `-w` do.

**Vectors**: a `vector_size` type is a handle of its typedef's, so two typedefs of one vector are two handles. The
checks that compare types take vectors of the same elements and size for one type, as clang does: `__m128i` and
`__m128i_u` differ in alignment alone, and every `_mm_loadu_si128((const __m128i*)p)` converts between pointers to
them.

Wider than the full pipeline, on purpose: a same-width constant in hex (`signed char c = 0xff`), a floating constant
that is no literal, a conditional's arm at a width's edge, a comma's floating value, a literal conversion in sizeof,
forward enum declarations, multiversioned functions, a warning a `#pragma clang diagnostic` turned off, a shift's
count that a comma or an assignment makes a constant (`x << (f(), 32)`, which clang doesn't fold), and the expressions
whose macro origin or volatile reads the path doesn't keep.

### Warnings the path wrote past (#4519, #4526, #4530, #4531, #4584, #4507)

Units clang warns of, or refuses, that the path wrote; each leaves now, the warnings but under `-w`, with refusals
under `tests/tape/warnings/`, `tests/tape/invalid-units/` and `tests/tape/fortify/`, and controls the path writes
(`tests/tape/valid-units/`, `tests/tape/fortify/derived-fit.c`):

- A static object's nested flexible array member set by a string (#4519): `tape_cc_init_string` leaves for a flexible
  member below the top level, whatever the storage, as `tape_cc_init_sub_frame` does for a braced list.
- A scalar member or element in braces of its own, clang's `-Wbraced-scalar-init` (#4531); under `-w` its value is a
  listed one, as clang's conversion is quiet in its braces. `{}` is quiet.
- A positive constant exactly as wide as its signed target, clang's plain Diag (#4530): the conversion check's reach
  gate no longer silences it, and a constant conditional whose skipped arm is such a decimal constant leaves
  (`tape_cc_skipped_width_arm`), as its discarded code can't say what the result converts to (`int c = 0 ? 226 : 1`
  leaves too, a silent unit).
- A 0 unary `+` made, made a pointer (#4584, `BUSTER_TAPE_LAST_UNARY_PLUS`); a const object's read an implicit conversion
  narrows (`BUSTER_TAPE_CONST_READ`): a const symbol's bytes are read and checked as a constant's
  (`tape_cc_const_value`). A const local with an initializer (`BUSTER_TAPE_LOCAL_CONST_KNOWN`) is noted at its
  declaration (#4252, `TapeConstLocal`, `tape_cc_const_local_note`, cold; a function's, the newest first, by its slot):
  - a scalar integer's constant initializer gives its value, which a narrowing read checks as a constant's
    (`const long t = 1; return t;` from an `int` function is now the path's, as clang's;
    `tests/checker/source-extensions/0074.c`);
  - an initializer clang can't fold makes every read of it, a member's or an element's too, quiet, as clang is: before
    the initializer's first conditional, logical operator or comma, a call of a function the unit declared that isn't a
    library function clang knows, or a read of an object that isn't const, of a parameter, or of a const local noted
    so, outside sizeof, `_Alignof`, typeof and `_Generic`'s operands (`tape_cc_initializer_unfoldable`; a builtin's
    call folds where its arguments do, but `__builtin_constant_p` and the others clang folds whatever their operands;
    an array's element goes on to its index: `main_unit_backend.c`'s `op = operations[kind]`);
  - a structure's or an array's initializer of constants alone gives its members' values (`tape_cc_const_local_members`,
    `TapeCC.const_members`, 128 a function: a list in order or designated, where an integer member's literal, negated
    literal or enumerator is known, any other value, an operator's, a braced sub-list's or a string's, is passed over
    and its member unknown; an unnamed member is zero), which a narrowing read of a known one checks as a constant's
    (`main_unit_backend.c`'s `const IrSizes sizes = { .instruction_count = 6, ..., .extra_count = sizeof ... }` read
    into a `uint32_t`);
  - every other initializer (a chain through another const local's, a union's, an aggregate member's elided braces, a
    designator of more than one step), and an unknown member, still leave where the conversion narrows, and so does a
    function's 65th const local and those after it.
  The bootstrap's units read 17 such locals (an assembler's layout and source, a preprocessor's error kind, the class
  sets of the -Wall variant); without `-w`, 11 more of its 49 units are the path's.
- Values made from such reads (#4584's operators, `BUSTER_TAPE_VALUE_CONST_DERIVED`) are held to what clang folds
  (#4252: 30 of the bootstrap's 50 units left for them without `-w`, and all 50 are the path's again):
  - a binary operator's result is one only where both operands fold, a constant or such a read or value
    (`global_object | hidden`, a run-time const, folds nothing);
  - a read through a const pointer is one where the pointer is a static object's, or a local one's
    whose initializer may be a constant (`BUSTER_TAPE_LOCAL_CONST_POINTER`, `tape_cc_const_pointer_note`: not a call's
    value, nor one made from a local's or a parameter's name);
  - where the path knows both operands' values (a constant's, a const local's note, a const symbol's bytes, a value it
    folded), a binary or unary operator's result is noted at its place on the value stack (`TapeCC.fold_values`, the
    first 64 places, by register and type: `tape_cc_fold_note`, for the bitwise operators, `+`, `-`, `*` and the
    shifts inside their width), and a conversion checks that value as a constant's (`take(g | 0x40)` of a `uint8_t`
    is quiet, `take(g | 1)` with `g` 256 leaves);
  - a conditional's arm of such a value counts no more bits than its type holds (`(uint16_t)(general | 1u << 11)`
    fits a `uint16_t`), and a const local's arm its note's value.
  `tests/`'s `-w`-free rows in the march table hold each against clang.
- A pointer's constant step past its last possible element, clang's -Warray-bounds of pointer arithmetic (#4526,
  `tape_cc_bounds_step`, from `tape_cc_binary_pointer` and the compound assignments' in-place path), but from a bounded
  array's start (`tape_cc_bounded_array`).
- A fortified call whose destination a constant step moved (#4507): TapeCC keeps the last constant step of a frame
  address (`step_from`, `step_to`) and the last register a global's array decayed to (`decayed_reg`, `decayed_sym`),
  stores on paths already taken; a step from that register keeps the symbol on its `REG_DISP`. The cold check sizes
  the destination by the object the step came from, and a global's address past its end or before its start leaves
  nothing (`buf + 8`, `buf - 1`). A stale record can only make a unit leave.

`tests/`'s differential wrote 939 units with these (934 at main `5edd8062`: the six new controls, less one of main's
units, the const local's above); c-testsuite's, musl's and SQLite's rows, with `-Wall` and `-Wextra` too, write what
main does. The pins stay main's.

### Initializer overrides under `-w` (#4203, #4218)

Under `-w` clang prints nothing for an override, and its object is the later entry's, so the path stays only where it
writes that object. A later entry writes over an earlier one's place, which is clang's object for a scalar. A braced
list replaces its whole sub-object, which the path's entries didn't write: the resolve zeroes what the list left of
the earlier entries (`tape_cc_init_zero_stale`), in a static object's bytes, or with stores at the walk's end for a
local's or a compound literal's (`int a[1][2] = { [0] = {1, 2}, [0] = {3} }` leaves `a[0][1]` zero). A string
literal replaces its whole array: its static bytes past the string are written zero too (`tape_cc_init_string`).
A brace-elided entry that reaches a string-initialized array leaves it zeroed, as clang's rebuilt array is
  (`{ .str = "aaa", .c = 1, 'X' }`, #4366: `88 0 0 0 0 0`, not `88 97 97 0 0 0`; likewise a designator that partly
  overrode the string first, `.t = "xz", .t[1] = 127, .l = 7, -128`). The walk's hull of its string arrays
  (`TapeInitTrack.string_low/string_high`, `tape_cc_init_string`) is checked where a cursor descent enters an
  aggregate (`tape_cc_init_in_string`); when the hull is exactly that array, `tape_cc_init_string_rebuild` zeroes it and
  the walk goes on into it, and otherwise (several strings, or part of one) the path leaves. A designator's descent
  isn't checked, so `{ .str = "aaa", .str[0] = 'X', 'Y' }` (clang keeps the other bytes) stays on the path. Runtime
  cases: `c_tape_test_cases.inc` (the `tests/tape/initializer-overrides/` fixtures, clang's results); the
  `print-*.c` drivers there are clang's outputs for the same objects.

It leaves, under `-w` as without it, where the path can't take back what it wrote:

- an overridden static address: its `R_X86_64_64` would stay
  (`int* p[1] = { [0] = &x, [0] = 0 }`). The marks are per run (`TapeCC.init_kept`):
  wider, a run with an address, of which only a constant was overridden;
- an overridden local's or compound literal's value whose expression had an effect, which clang doesn't evaluate
  (`[0] = f(), [0] = 1`, `(g(), 1)` and `(y = x)` too), and a local's record's value with an effect that a later list
  or value replaces. An effect is an assignment, `++`, `--` or a call that the entry compiled (`TapeCC.seq_mods` and
  `TapeCC.calls`, `tape_cc_init_effects`): wider, a pure function's or a builtin's call; a miss, a volatile read,
  which the path doesn't keep. A value without one, a load's included, is written over as a constant is: the RAD
  Debugger's `arena_alloc(...)` reads its defaults from globals in a compound literal and then takes the caller's;
- a walk that designated a union's member, where an override drops the other member's bytes (wider: any override in
  that walk);
- a replacing list that leaves part of a byte of a local's bit-field;

`test-tape`'s refusals hold each, with and without `-w` (a refusal's `quiet_reason`); its programs hold the
overrides the path takes, static and local, nested and partial, loads and constants a later entry overrides in the
RAD Debugger's way, and designators in descending, shuffled and repeated order.

The log costs one store a run whatever the order of the designators; the old insertion kept the spans sorted with a
binary search and a `memmove` each, 8×N×(N−1) bytes moved for N designators going down. The whole compile of
`int a[] = { [i] = 1, ... }` with N designators at even places, main's and this change's, on the 9700X (Release,
`znver5`, `-c -w`, pinned to CPU 2, the mean of 50 runs under `perf stat`; every object's `.data` the same
[record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-initializer-overrides-4218-2026-12-06)):

| N | ascending | descending | shuffled |
| ---: | ---: | ---: | ---: |
| 1,024 | 0.19 → 0.19 ms | 0.21 → 0.17 ms | 0.21 → 0.18 ms |
| 2,048 | 0.21 → 0.20 ms | 0.32 → 0.20 ms | 0.33 → 0.22 ms |
| 4,096 | 0.28 → 0.26 ms | 0.84 → 0.26 ms | 0.65 → 0.29 ms |
| 16,384 | 0.70 → 0.58 ms | 11.83 → 0.59 ms | 6.59 → 0.68 ms |

Descending designators take the one pass over the log; shuffled ones the radix sort of the runs' starts, 60
instructions a designator at 16,384 over ascending's. The sort and the sweeps stay scalar: they run only where a jump
went back, which `sqlite3.c`'s initializers never do (G2's count moved by 315 of 23.8 million), the sort's passes are
a histogram's and a scatter's over the bytes that vary, and each sweep's union-find depends on the one before it.


## Code clang doesn't emit (#4590)

Clang -O0 makes no code for a statement no path reaches from the function's entry (after a `return`, `break`,
`continue`, `goto` or a noreturn call, until a label; the branch a constant condition never takes, where the condition
is an integer constant it folds), and its backend drops the blocks the entry doesn't reach; nor does it emit an internal
function that nothing it emits calls or takes the address of (`static`, `static inline`, one only dead code calls, one
only an unused internal object names) unless it is `used`. The path compiles all of them (their checks are the unit's)
but drops their relocations and fixups, so that the object names nothing only that code names and a program that calls
an undefined function only there links, as clang's does:

- A span of statements no path reaches opens at a statement's start where the reachability (`TapeCC.unreachable`) says
  so and closes at the next statement that is reached, before a statement's end makes code (a `for`'s step and a `do`'s
  condition, which a `continue` reaches; a switch's dispatch) and at the function's end (`tape_cc_unreached_span`); a
  constant-false `while` or `for` body, and the branches of an `if` whose constant clang doesn't fold (a pointer's, a
  floating one's, `x && 0`), are kept, as clang keeps them (`BUSTER_TAPE_REACH_KEPT`). A dropped relocation's type is 0
  and a dropped fixup's 1 until the unit's end takes them out, so that `label_refs`' indices hold.
- Every call of a static function is a fixup now, defined yet or not (the unit's end patches it as before), its
  addend the caller's index, so that the unit's end (`tape_cc_unreached_end`) has every call: a function of external
  linkage, a `used` one (`TapeCC.used_symbols`) and one a data section's relocation names (not from inside an internal
  object nothing names) are the roots, and calls, then `.text`'s addresses (scanned only where an unreached function
  is named at all), reach the rest. An unreached function's relocations and fixups are dropped, and an undefined
  symbol only dropped ones named isn't referred to. The graph runs only where it can matter
  (`tape_cc_unreached_matters`: an unnamed internal function's call or undefined reference, or a dropped reference to
  an internal function). A unit where a symbol may be joined by name to an internal function (an alias, a weakref, a
  labeled internal function, a label that spells one's name: `tape_cc_unreached_joined`) keeps its functions; glibc's
  labeled declarations join none.
- Its cost: sqlite3.c's hosted count moves +1.24% (`tools/ci/compile-count/tape-semantic-gaps.txt`, with #4451's
  marks): the fixups of calls of defined functions and the graph, which sqlite3.c needs (`allocateSpace` is called only
  after a return).
- Not modeled: a label that only a jump from dead code reaches (clang's backend drops it; the path, like the full
  pipeline, keeps it); a span's statements in a constant-false loop's body, which are kept; a closing brace's code (a
  cleanup's call), which is kept. A lane's snapshot refuses a preamble that dropped any or declared a `used` symbol.

`test-tape`'s `tape_test_unreached` compiles `tests/tape/unreached/dropped.c` (the shapes clang drops, after which code
a jump reaches runs) and `kept.c` (eight that clang keeps, each its own undefined name).

## Vector literals filled whole (#3817)

The intrinsic headers write `_mm512_setzero_si512` as `(__m512i)(__v8di){0, 0, 0, 0, 0, 0, 0, 0}` and
`_mm512_set1_epi32` as a list of sixteen `__s`; the compiler's own sources call those sets about 5,650 times. A compound
literal's object was zeroed and then given each element, a store each (`_mm512_set1_epi32` 41 instructions).
`tape_cc_vector_fill` looks at a vector's list at its `{` first:

- **Zeros**: every listed element a zero constant (`0`, `0LL`, `'\0'`, `0.0f`, `0.0`; fewer than the vector's elements
  too). At 32 bytes with AVX, and at 64 with AVX-512F, VEX's `vpxor` of a register and one store fill it; otherwise
  the zero stores as before. Either way no element is stored.
- **One name**: the same name listed once for each element, an automatic object (in its slot, or a home's register,
  #3820) of the element's own type, const or not; not volatile, static, global, another type's (whose elements
  convert) or parenthesized. Its object is broadcast and stored: `vpbroadcastb`, `w`, `d` or `q` from memory with VEX at
  16 and 32 bytes (AVX2) and EVEX at 64 (AVX-512F, and AVX-512BW for bytes and words); a home's register by EVEX's
  form of a general register (with AVX-512VL below 64 bytes), or where only AVX2 is there by `vmovd` or `vmovq` and
  VEX's broadcast of the vector register. Where the function's features have neither, its elements are stored.

The list's names are read as its elements would be (`BUSTER_TAPE_WALL_NAME`: -Wall's uses, `-Wuninitialized`), and its
`}` is then the operand state's next token: `tape_cc_operand_slow` hands it to `tape_cc_compound_filled`, which ends the
literal as its elements' end does (its value, a vector clang may know). Any other list (a lane short, two names, a zero
among names) is the elements' as before. `tests/tape/selfhost/vector-fills.c` runs by the driver at x86-64-v4, -v3 and
-v2; `tests/tape/vector-fills/windows.c`, one of `test-tape`'s programs, has lists of 64 zeros and of 64 names read
ahead across the windows' edges (without AVX: zero stores, and the names' elements stored).

## Shuffles by unpacks and runs (#3817)

`__builtin_shufflevector` with constant selectors (the headers' `_mm512_unpacklo_epi32`, `_mm512_broadcast_i32x4`,
`_mm512_castsi512_si128` and the other casts) was built element by element, a load and a store each after the
result's slot was zeroed (`_mm512_broadcast_i32x4` 47 instructions), but for four 32-bit lanes of 16 bytes (#4042's
SSE2 shuffles, kept). `tape_cc_vector_shuffle` now takes, in turn:

- **An unpack** (`tape_cc_shuffle_unpack`): operands and result of one size, and in each 128-bit lane the low (or
  high) halves of a's lane and b's interleaved, a's first: `punpckl`/`punpckh` of bytes, words, dwords or quadwords,
  SSE2's at 16 bytes, VEX's at 32 with AVX2, EVEX's at 64 with AVX-512F (BW for bytes and words; quadwords W1).
- **Runs** (`tape_cc_shuffle_runs`): each maximal run of consecutive elements of one operand is copied by the widest
  moves that fit, 16 bytes through an XMM register (SSE2's `movdqu`, every function's; a run that reads the 16 bytes
  the register holds doesn't load them again) and less through r11. A run of one element is a load and a store, as
  before; the `-1` selectors' lanes are zeroed run by run, or the whole result first where that takes fewer stores
  (`tape_cc_zero_stores`: every other selector `-1`), as it was, so no shuffle's code grew.

`_mm512_broadcast_i32x4` is 12 instructions. The vector builtins are bound only in a unit that includes the intrinsic
headers (`tape_cc_vector_builtins_bind`), so `tests/tape/selfhost/shuffles.c` includes them at every `-march`; it runs
by the driver at x86-64-v4, -v3 and -v2 against clang -O0's values (every unpack shape, runs of several shapes, fixed
random selectors, `-1` selectors and the headers' own shuffles).

## Transparent unions (#4243)

GNU's `transparent_union` on a union (`c_tape_transparent.c`): said before the union's body, after it, or on a typedef
of a union whose members aren't all pointers. A typedef of pointers alone (glibc's `__SOCKADDR_ARG`) is still the
first member's type under the typedef's name (`tape_cc_transparent_spelling`). The union stays a union, marked
`BUSTER_TAPE_MARK_TRANSPARENT`, and follows clang's code (`useFirstFieldIfTransparentUnion`, probed at `-O0`):

- **Arguments** of the union's type, to a parameter of it or past a prototype's parameters, travel in the first
  member's convention (`tape_cc_call_general`; the record fast path doesn't take them): a short sign-extended, a
  pointer in a register, a record by its own classes, an `__int128` in two registers.
- **An argument of a member's type** initializes the first member, in order, that takes it, as clang checks each
  member's assignment: a null pointer constant to a pointer member, an arithmetic value to an arithmetic member, a
  pointer to a pointer member of the same pointee or of `void` that keeps its qualifiers, a record to a member of
  its type. It goes into a temporary of the union's, which then travels as the first member.
- **A parameter** of the union's type is received the same way into the union's slot (no home). One the caller left
  on the stack is copied to the frame.
- **`va_arg`** of the union's type fetches its first member's.
- **A return** takes the union's own classes, as any union's.
- **Compatibility**: GNU's merge (`mergeTransparentUnionType`) makes a function's parameter of the union's type
  compatible with one of a member's type. The path applies it where it compares types as C does
  (`tape_cc_types_compatible_c`: `_Generic`, `__builtin_types_compatible_p`, an alias's type). Elsewhere the two
  stay apart and the unit leaves. A redeclaration that needs the merge gives the function a composite type, with the
  member's type in place of the union's, which the path doesn't make. The same goes for a conversion, comparison or
  conditional between pointers to two such functions.

Clang ignores the attribute, saying so (`-Wignored-attributes`), for a union without members, a floating or vector
first member, a member of another size or aligned past the first, or a bit-field: the path leaves for that warning.
Under `-w`, where the warning is off, the union stays a plain union, as it does in clang.
It also leaves for:

- a struct's or an enum's attribute;
- the attribute on a union declared without its body;
- a union aligned past its first member. Clang passes such a union as itself, at its own size and alignment, once
  the registers run out (`getIndirectResult` of the original type), and the path doesn't follow that.
- the attribute said after a function's type took the union. The typedef of a union used before is one-pass code the
  path doesn't revisit.

`tests/tape/selfhost/transparent-unions.c` runs by the driver against clang -O0's values. It checks each side of a
call against the first members' plain convention, which is clang's already. A plain function is called through a
pointer to one of the unions' parameters, and a function of the unions' parameters through a pointer of the plain
types. These calls go in registers and on the stack, and through `va_arg` both ways.

## Loops inside statement expressions (#4243)

A statement expression's `while`, `do` and `for` (`c_tape_stmt_loops.c`), with `break` and `continue` that stay
inside it. The engine that reads a statement expression's statements inside the expression machine keeps a control
record for each open statement (`TapeStmtControl`); a loop is one more. Its condition and a `for`'s step are frames of
the engine, as an `if`'s condition is.

- **Before a loop,** the values of the expression around it leave their registers, as before an `if` or a `do`. A call
  in the loop's body would otherwise spill them on its path, again each time around.
- **`while (C) S`:** `C`'s start is the loop's top. Its false jumps and the breaks are the exits, and `S` ends with a
  jump back to the top, where a `continue` jumps too.
- **`do S while (C);`:** a `break` jumps past `C`, a `continue` to `C`'s start.
- **`for (I; C; E) S`:** `I` is read as a statement, in the `for`'s own scope.
  - `C`'s start is the condition's place; its false jumps and the breaks are the exits.
  - `E` is placed after `C`, behind a jump around it into `S`, and ends with a jump back to `C`.
  - `S` ends with a jump back to `E` (to `C` where `E` is empty), where a `continue` jumps too.

  No token is read twice. Each turn of such a loop takes one jump more than the statement machine's, which replays
  `E` after `S`.
- **`-Wunsequenced`:** the sequence check (`c_tape_sequence.c`) reads each of the loops' clauses as a full expression
  of its own.

These leave the unit:

- a `break` or `continue` that would leave the statement expression;
- a loop whose condition is the constant false, whose body clang's code keeps;
- `goto`, labels, `switch`, `return` and `asm` inside a statement expression.

A statement expression holds no cleanup or variable length array (both leave), so a jump crosses nothing it must undo.
An empty body after a loop's `)` is warned (`-Wempty-body`) more widely than clang warns it, so that unit leaves too.

`tests/tape/stmt-expr-loops/loops.c`, one of test-tape's programs, runs these loops against clang's value. Its counters
and sums are the function's own locals, read after the statement expression. It also covers:

- values of the expression around a loop;
- calls in a loop's body;
- a `do`'s and a `while`'s `continue`;
- nested loops and statement expressions;
- conditions with the comma operator.

## Contraction (#4451)

Clang's default `-ffp-contract=on` fuses a floating product and the sum or difference it is an operand of (`a * b + c`,
`c - a * b`, `-(a * b) + c`, `x += a * b`, of scalars and floating vectors) into one FMA where the target has it, which
rounds once. The driver's answer for the unit's target features has `BUSTER_C_TAPE_FEATURE_FMA` and
`BUSTER_C_TAPE_FEATURE_CONTRACT` (clang's `on`); where both hold (or the function has a target attribute), and no
contraction pragma in force says otherwise, or one says on (`tape_cc_fma_contracts`), each floating product the reducer makes marks its place on the value stack with its type
(`tape_cc_fma_product`), with the result's type (#4252: a qualified or a typedef's left operand's type, kept until
after the mark, read as a conversion, and such a sum was written unfused without leaving); a unary operator, a cast to the same type, a conditional's arms and a comma's right operand
carry the mark, and an expression, a compound literal's element and a comma's right operand start above the marks. A
conversion between (to a wider or an integer type) ends it, as it does clang's. At a `+` or `-` of a marked operand
(`tape_cc_fma_operands`):

- **Fused** (`tape_cc_fma_fuse`), for scalars where the unit's target has FMA, no evaluation method or floating
  environment is in play, and clang's operand is the one the path can take (the left product where both are):
  where the product's `mulsd` is the last instruction made, it is taken back (its relocations too) and one
  `vfmadd213`, `vfmsub213` or `vfnmadd213` makes the sum in the product's register; where the other operand's code
  followed it, a left product whose operands are constants, static objects or named locals, none volatile, with no
  assignment, `++`, `--` or call since (`tape_cc_fma_again`), is made again into the FMA from them and the first product
  is left unused; a left product of a computed first operand whose factor is such a source (#4252:
  `tier1_pipeline_benchmark.c`'s `(double)time.tv_sec * 1e9 + (double)time.tv_nsec`) is unmade where it is
  (`tape_cc_fma_unmade`, `TapeCC.fma_fuse` 5): its instruction becomes a nop of its length (one of 8 or 9 bytes whose
  displacement takes a static factor's relocation), its register holds its first operand still, and the factor is
  loaded again into the FMA. A cast or a unary operator of the sum's other operand leaves the product the one to fuse
  (only a conditional's arm after it makes another value). The sum's other operand is converted first where it is an integer (`ms * 10.0 + *z - '0'`). A
  product a unary operator, a cast or a conditional took since is another value, which no fusion takes
  (`TapeCC.fma_slot` forgets it): such a sum leaves. A compound assignment's product (`x += a * b`, `x -= a * b`;
  #4252: `tier1_sweep.c`'s `c->reads += (double)lr * s->frequency[b]`), clang's right operand, is taken back before the
  object's value is loaded, which would follow it (`tape_cc_fma_take`, `TapeCC.fma_fuse` 4), and fused with that value,
  converted to the product's type where it is narrower or an integer; where the object's address was made again since
  the product, it leaves.
- **Left** to the full pipeline (#1239), which fuses as clang does: every other shape (a negated product's sum, a
  vector's, a left product of computed operands that other code followed).

Without FMA (`-march` unset), with `-ffp-contract=off` or `fast` (whose -O0 code clang leaves unfused) nothing is
marked and the path writes the unit as before. Under the differential's `-march=znver5`, sqlite3.c keeps the path with
clang's nine FMAs (`setRawDateNumber`'s and the date functions'), and its run agrees with clang's build; shell.c's
`timeDiff` (a computed operand) left until #4252's unmade products, and is the path's now. `test-tape`'s `tape_test_contraction` holds `tests/tape/contraction/`: fused.c's
six shapes fused on znver5 and unfused without FMA or contraction, each run clang's; compound.c's compound
assignments (doubles, floats, a float object of a double product, an integer object, through a pointer, a volatile
object, an array element) fused likewise, beside the compound shapes clang doesn't fuse; leaves.c's shapes leave;
pragma.c's file-scope `FP_CONTRACT ON` fuses under `-ffp-contract=off`; qualified.c's products of const, volatile and
typedef's operands fuse; unmade.c's computed left products fuse on znver5 and not without FMA or contraction; converted.c's products clang doesn't fuse written. `tape_test_driver_programs`'
`tests/tape/selfhost/contraction-pragmas.c` has each pragma in its function and an `OFF` block, a `DEFAULT` block and
the unit's products after them, fused or not as clang's.

## Smaller semantic gaps (#4591, #4601, #4642)

- **u8 literals** (#4591): in C23 a `u8` string literal is an array of `unsigned char` (char8_t), clang's
  (`tape_cc_string_element`), before C23 of `char`: `_Generic`, `sizeof`, a decayed element's sign, and C23's
  `-Wpointer-sign` of one converted to a pointer to `char`, which leaves. `tape_test_utf8_strings` compiles
  `tests/tape/utf8-strings/` with `-std=c17` and `-std=c23`.
- **Literals' prefixes and bytes** (#4715, #4693): `u`, `U` and `u8` are encoding prefixes from C11 alone, and `u8`
  before a character constant from C23 (`front_encoding_prefix`, the request's `before_c11`): before C11 `u8"a"` is
  the identifier `u8` and a string, as clang lexes it. A wide literal (`L`, `u`, `U`) initializing a char array leaves
  (clang's "initializing char array with wide string literal"). A narrow or `u8` literal with a byte that isn't UTF-8
  leaves too (clang's default -Winvalid-source-encoding, the full pipeline's error): the literal's scan marks a byte
  past ASCII (one mask a step) and only then reads its sequences (`front_utf8_valid`), and the string a `#` spells
  from such bytes leaves as well; in a directive's line such a literal is `TAPE_FRONT_UNTAKEN`, so a macro that isn't
  used, a comment and a skipped group stay quiet. `tape_test_literals` compiles each form with clang's result.
- **`__PRETTY_FUNCTION__` after a prototype** (#4601): a definition with an empty parameter list after a declaration
  with a prototype spells clang's `()`, as the full pipeline does since #4554;
  `tests/tape/pretty-function/signatures.c` has two.
- **A lane's preamble with library builtins** (#4642): a snapshot refuses a preamble that made a library builtin's
  symbol (`TapeCC.library_builtins`, which a later declaration of its name reads), so that a unit restored from it
  leaves as it does alone; `tape_test_lane_library_builtins` compiles three such units on one lane, in both orders,
  against their objects alone.
- **Asm labels** (#4712): only a declaration's declarator takes one, once, right where it ends and before its
  attributes (`tape_cc_asm_label`, `TapeDeclarator.label`, its outermost frame alone), as clang parses it: a
  parameter's, a member's, an enumerator's, one inside the declarator's parentheses, a second one and one after an
  attribute are tokens no reader takes, and the unit leaves. A label other than an earlier declaration's ("conflicting
  asm label") and one on a symbol the unit has used ("cannot apply asm label ... after its first use") leave
  (`tape_cc_label_again`), and so does a register variable's label that names no register clang knows
  (`x86_register_name_valid`, as an asm clobber's). `tape_test_asm_labels` compiles each, and the forms the path writes
  with clang's results.

## The preprocessor's odd inputs (#4688, #4690, #4691, #4692, #4704)

Shapes the front kept where clang and the full pipeline read otherwise now leave (or, where noted, are read as clang
reads them):

- **Skipped groups** (`front_skip_scan`, #4688): a comment or a NUL between a line's `#` and its name leaves; a NUL is
  white space before a `#` (the line is a directive, as clang reads it); a block with a `\u`, `\U` or `\N` takes no
  quiet-stretch jump, so a universal character name far from any `#` is checked; an `#elifdef` or `#elifndef` leaves
  at any nesting depth.
- **The command line** (#4690): its `-D` and `-U` are read from `<command line>`, a user file as clang has it, so a
  definition another one or a predefined macro's differs from leaves (`-Wmacro-redefined`); a value with a line's end
  or a final backslash leaves (`front_command_line_text`).
- **Diagnostics** (#4691): `#pragma GCC system_header` in the main file leaves (ignored under `-w`, as clang does); a
  `#define` or `#undef` of a `__STDC...` macro or `__FLT_EVAL_METHOD__` outside the predefines leaves without `-w`
  (`-Wbuiltin-macro-redefined`); the preprocessor's four default warnings (#4744, `front_bail_quiet`'s
  `BUSTER_C_TAPE_QUIET_*` from `pp_tape_quiet_warnings`): an empty character constant where its token is read
  (`-Winvalid-pp-token`, `front_lex_literal`), `__VA_OPT__` as a `#define`'s or `#undef`'s name
  (`-Wvariadic-macros`), an undefined `true` in a condition (`-Wundef-true`, live in `front_evaluate`, wider where
  the simple/token paths resolve a name to it), and a macro expansion producing `defined` in a condition
  (`-Wexpansion-to-defined`: an object-like body token in `front_condition_expand_name` and in
  `front_substitute`'s in-line scans of a body and of a substituted argument); each leaves where the command
  can print its family and stays where it turns the family off;
  a redefinition that differs only in white space after a stringifying `#` leaves;
  `defined(` whose name no `)` follows before anything expands leaves; an `#if` of 1,024 `!` goes to the full
  evaluator, which leaves; an include candidate that can't be opened for another reason than its absence (a loop of
  symbolic links, a name too long) leaves. `#include "/dev/null"` stays the path's, as clang compiles it (the full
  pipeline's "file not found" there is its own).
- **Poison** (#4692): `_Pragma("GCC poison ...")` leaves, and a poisoned name a `##` makes leaves.
- **FIFOs** (#4704): the main file and every include candidate are opened with `O_NONBLOCK`; what isn't a regular file
  (or an empty character device) leaves, so a FIFO no process writes no longer blocks the path.

`test-tape`'s refusals hold each, `tape_test_command_line_macros` the command line's, `tape_test_skipped_nul` a NUL
before an `#else` (the path's, `run(5)` 7), and the search directories' test a FIFO and a loop of symbolic links.

## -Wall (#4250)

#4243's list 3 sends a command to the full pipeline before the path is tried when it has any warning option but
`-w`. -Wall turns on warnings that are off by default, and most real builds ask for it: since #4250 a command whose
semantic warning options are `-Wall` (and `-w`, which turns every warning off and goes to the plain unit) goes to the
path's -Wall variant, `c_tape_w.c`: c_tape.c's unit compiled a fifth time, with `BUSTER_TAPE_WALL` set, entered by
`c_tape_try_compile_w` (`check_driver_tape_warnings` in the driver chooses it, for one file, several files and a link's
units; `-g` with -Wall stays the full pipeline's). Its hooks (`c_tape_wall.h`) are nothing in the other units, whose
code is instruction for instruction what it was (G2), and run its checks (`c_tape_wall.c`) on the generator's sides:

- **The names' words.** A word a name (`TapeWall.words`): a block's binding saves the word it replaces beside its undo
  record and its scope's end checks and gives it back (`tape_cc_bind`, `tape_cc_scope_close`). Every name an
  expression reads (`tape_expr_push_ident`) and every one read elsewhere (a for statement's condition and step taken
  whole, sizeof and typeof of a name, offsetof's index, an asm statement's operands) marks it by its operator: an
  assignment's target, an increment, its address.
- **What it leaves for**, each the full pipeline's rule where the path holds what it reads and wider where it doesn't:
  a block's object never named (`-Wunused-variable`) or only set, where the setting's holder is a statement's `;`, a
  for statement's step or a comma's left operand (`-Wunused-but-set-variable`: a read is counted, and a comma that
  discards an assignment whose value was taken for one takes it back); a block's typedef never named; a file-scope
  function or object with internal linkage nothing names at the unit's end, but an inline function and a `used` one
  (`-Wunused-function`, `-Wunused-variable`, `-Wunused-const-variable`); a file-scope static every declaration of
  which is a system header's is never such a leave (#4800: clang 23's `amxfp8intrin.h`, in every `<immintrin.h>`
  unit, declares `always_inline` statics that aren't `inline` and nothing calls; the plain variant leaves there as
  reportable, and the reporting variant, which knows each declaration's inclusion, stays, as it does for a system
  header's pedantic forms); a label nothing names; a plain scalar
  automatic object read before anything writes it (`-Wuninitialized`), where a for statement's step, read before the
  body in the text, needs the body to write what it reads on every way to the step and leaves it unset past the
  loop; a for statement whose condition's variables nothing changes and nothing jumps out of, and a step repeated as
  the body block's last statement (`-Wfor-loop-analysis`); && inside || (`-Wlogical-op-parentheses`); a subscript of
  plain char's type; a signed << as a truth (`-Wint-in-bool-context`); `x = x` (`-Wself-assign`, wider: a macro's too);
  clang's CFG builder's tautologies, read from the tokens beside a logical operator or an equality and decided at the
  operand's own type (`-Wtautological-negation-compare`, `-overlap-compare`, `-bitwise-compare`, and a | of a nonzero
  constant as a truth); and in the front, a pragma no handler knows (`-Wunknown-pragmas`, `fenv_access` among them).
- **The forms #4731 added.** A write counts for `-Wuninitialized` only where the flow analysis keeps it
  (`tape_wall_reaches`): not in a constant condition's branch never taken, an operand a short circuit or ?: doesn't
  evaluate, sizeof's or typeof's operand, nor in code nothing reaches (after a return, a goto, a break or a continue,
  before a switch's first case), so a read the text order puts after such a write still leaves; a read in code nothing
  reaches doesn't, and a declaration's own initializer always counts. A label makes what follows reached, except where
  the function's outermost level is already code nothing reaches and no goto nor label's address in reached code came
  before it (`tape_wall_label`: musl's `recvmsg.c`, whose `if (SCM_TIMESTAMP == SCM_TIMESTAMP_OLD) return;` leaves the
  rest to a `goto` before any case). A << converted to `_Bool` anywhere a conversion reads its shape: an initializer, an
  assignment, a return, a call's argument to a `_Bool` parameter (`tape_wall_argument`) and a ?: arm
  (`-Wint-in-bool-context`); a subscript by a bit-field of plain char (`-Wchar-subscripts`); a parenthesized name
  assigned to itself, `(x) = x` and `((p)) = (p)` (`-Wself-assign`); a | of a nonzero constant whose parentheses make it
  a truth, `!(x | 2)`, `y && (x | 2)`, a do statement's condition (`BUSTER_TAPE_LAST_WALL_OR` passes through them).
  `tests/tape/wall/` has a unit each leaves and `forms-fine.c` and `uninitialized-dead-tail.c`, which it writes.
- **The unused attribute** (#4673): a block's object or typedef, or a file-scope function or object with internal
  linkage, that any of its declarations marks `__attribute__((unused))` is never unused nor only set, as with clang. The
  -Wall variants keep the attribute in the declaration's rarer record (`TapeRareAttributes.unused`,
  `tape_wall_attribute`); the other units read it as before. GNU's spelling `__attribute__((maybe_unused))` is an
  attribute clang doesn't know (`-Wunknown-attributes`): every unit leaves for it (the plain unit wrote it before).
  `tests/tape/wall/marked-unused.c` and `marked-one.c` hold both ways.
- **Wider than the full pipeline**, so the unit leaves where clang is quiet: an assignment to itself a macro wrote
  (musl's `regcomp.c` and `strsignal.c`), a static object's or function's in a header, a tautology's shape the window
  doesn't hold whole.

Where the variant writes a unit, its object is the plain unit's, byte for byte: `test-tape` compiles every case by it
at the path's window sizes and the tests' (`the -Wall variant wrote N of its M compiles (K of the L with -Wextra's
checks), each the plain unit's object`), and sqlite3.c's and Lua's 34 files' objects are the plain ones. The correctness row ("Compare the tape path
with the full pipeline on tests/'s and c-testsuite's C files") runs the differential again with `-Wall`: `tests/` at 0
and 806, c-testsuite's programs at 0 and 181, musl's `src/` with its build's options at 0 and 1,190 (1,162 before #4647's variant said `endian.h`'s shift under -Wall).
`tests/tape/wall/` has, for each family, a unit the variant leaves and one it writes.

**Severity options.** `-Werror` and `-Wno-error`, `-Wno-error=` of a group the catalogue knows, and `-Werror=` of a
group -Wall holds, beside -Wall and without `-w`, change only how a printed diagnostic is printed, and the path prints
none: the driver lets them through to the plain unit or the -Wall variant (the gate's old `-Werror`/`-Werror=return-type`
term is gone). `-Werror=` of a group they don't already turn on, of a family the full pipeline doesn't implement or
beside `-w` (clang keeps such a group an error through it), and `-Wno-error=` of an unknown name (a warning of its own)
still send the unit to the full pipeline first. A unit the reporting variant would write and print a warning for
(#4403) is the full pipeline's under `-Werror`: tests/'s two `tape/reports/` units, of the plain `-c`'s 940. test-tape's
`tape_test_warning_errors` holds each form to the unit it writes or leaves; the correctness row's `-Wall` run over
`tests/` adds `-Werror -Wno-error=unused-variable -Werror=unused-label` and still writes the `-Wall` count.

**-Wextra.** `-Wextra` and `-W`, its old spelling, go to the -Wall variant too, with -Wextra's checks, and `-Werror=` of
a group -Wextra holds goes beside it. Of -Wextra's groups the full pipeline gives three
(c_check_warning_policy.c's `wextra`; the others it doesn't implement, and `-Winitializer-overrides` is on by default),
and the variant leaves for each:

- **`-Wunused-parameter`**: a definition's named parameter its body never names. Its binding is tracked as a block's
  object is (`tape_wall_parameter`, after `tape_cc_bind` in `tape_cc_parameters`), and the body's end asks. The -Wall
  variant leaves for it, wider for a parameter marked `unused`, and marks the unit reportable where it is the first
  reason: the path then says it (below).
- **`-Wunused-but-set-parameter`**: one every use of sets, by `-Wunused-but-set-variable`'s rule.
- **`-Wsign-compare`**: an integer comparison whose common type is unsigned and whose promoted operands differ in sign
  (`tape_wall_compare`, from `tape_cc_binary` before its branches), quiet where the signed operand can't be negative (a
  constant that isn't, a narrower unsigned type's value or a _Bool's, a truth: a comparison's, a logical operator's, a
  `!`'s, which the reduction passes as `TapeWall.truths`), for `==` and `!=` with an unsigned constant below the common
  type's sign bit, and for `s < 0u` and `s >= 0u`. Wider where the full pipeline's ranges prove more, as clang's do: a
  sum or difference of non-negative operands (three of musl's units: `strverscmp.c`, `crypt_sha256.c`,
  `crypt_sha512.c`), a mask, and two constants compared.

The `(n) =` rule (a macro's assignment to its argument) now asks that no unary operator is under the parentheses:
`*(p) = v` reads `p` (Lua's `lua_numbertointeger`), which `-Wunused-but-set-parameter` and `-variable` need. test-tape
runs every other window size of the -Wall variant's compiles with -Wextra's checks (`(K of the N with -Wextra's
checks)`), each written object the plain one. The correctness row runs the differential once more with `-Wall
-Wextra`: `tests/` at 0 and 804, c-testsuite's programs at 0 and 179, musl's `src/` at 0 and 1,099 (788 and 550 before
#4647 said an unused parameter). `tests/tape/extra/` has a unit for each family
and ones they write.

**Saying an unused parameter (#4647).** Most of musl's units with `-Wextra` warn for an unused parameter, a stub's, and
each paid the -Wall variant's attempt and then the full pipeline. Where the -Wall variant leaves for one first
(`Tape.bail_reportable`), the driver compiles the unit again by the -Wall variant that reports, `c_tape_wr.c`
(`BUSTER_TAPE_WALL` and `BUSTER_TAPE_REPORT`, `c_tape_try_compile_wr`), as it compiles a plain unit's reportable one by
the reporting variant ([What the path says](#what-the-path-says-4403)). Its checks are the -Wall variant's; an unused
parameter it says, and the reporting variant's families too, so `-Wall`'s `endian.h` units are written as well:

- **Where its name is.** `tape_cc_header_take`, which copies a file-scope definition's tokens before its body for
  `__PRETTY_FUNCTION__`, gives the variant their places (`tape_wall_header`). At the first parameter bound, the
  parameter list is the header's last `)` and its partner (`tape_wall_parameter_list`); each parameter's name is the
  list's first identifier that is it before a `,`, the `)`, a `[` or an attribute (`tape_wall_parameter_spot`).
- **What it says**, at the body's end (`tape_wall_function_end`), after what the body said and in the parameters'
  order: `unused parameter 'NAME' [-Wunused-parameter]` and the line with the caret under the name, the full pipeline's
  bytes. Nothing for one with the unused attribute (`unused`, `maybe_unused`, with or without underscores) between the
  list's commas around it, one a later parameter's type names (`int n, int a[n]`, which the full pipeline counts as a
  use), or one in a system header.
- **What it leaves**, with `a warning the reporting variant can't say exactly (an unused parameter whose name it can't
  place)`: a name a macro's expansion wrote, a definition whose list isn't its header's last brackets (an old-style
  one, an attribute or an asm label before the body), a header past 512 tokens, a set-aside body compiled at the
  unit's end, a function of more than 64 parameters.
- **When the driver asks it**: the reporting variant's layout options (`check_driver_tape_wall_reports`), and each
  family it says a warning, not an error: `-Wshift-op-parentheses` and `-Wstring-plus-int` on, and none of the three
  made an error by `-Werror` or `-Werror=`. A command of several files asks it too (`check_units_tape`), without the
  lane's cache.

A parameter with the unused attribute is neither family's (#4675): the full pipeline, as clang, says neither
`-Wunused-parameter` nor `-Wunused-but-set-parameter` of it, so the variant leaves it untracked
(`tape_wall_parameter`), and a `-Wunused-but-set-parameter` leave marks the unit reportable too, for the variant to
find the attribute (`tests/tape/extra/marked-set-parameters.c`). test-tape holds the variant with `c_tape_report_test.c`'s second table
(`c_tape_wall_report_test_cases.inc`, clang's standard error under `-Wall -Wextra`): units the -Wall variant must leave
as reportable, said at every window size and written as the plain unit's object under `-w`, and two it must leave.
`tests/tape/extra/said-parameters.c` and `included-parameter.c` are the driver's. With `-Wall -Wextra` the
correctness row's counts are `tests/` 804, musl's `src/` 1,099 (550 before); with `-Wall`, musl's `src/` 1,190.

**Warning groups.** Each family the variant leaves for is a bit of `CTapeRequest.wall_families`
(`BUSTER_C_TAPE_WALL_*`), and the variant leaves only for the families the command turns on (`tape_wall_on`). The driver
asks the full pipeline's own policy of each family's warning with the command's options (`check_driver_tape_families`,
`check_diagnostic_may_report` before a source's pragmas: the front leaves for a pragma that turns a warning on, and one
that turns warnings off only narrows what the full pipeline prints). So `check_driver_tape_warnings` (the gate's term)
takes, besides `-w` and the severity options:

- `-WNAME` of a group -Wall or -Wextra holds that the full pipeline implements (`-Wall`, `-Wextra`, `-Wunused`,
  `-Wunused-parameter`, `-Wsign-compare`, `-Wformat`, `-Wreturn-type`…), and `-W`;
- `-Wno-NAME` of a group the catalogue knows: turning warnings off, where the variant then writes the units the full
  pipeline compiles quietly;
- `-Wfatal-errors`, `-Wno-fatal-errors` and `-Wno-system-headers`.

- `-Wpedantic`, `-pedantic`, `-pedantic-errors`, `-Wformat=2` and `-Wformat-nonliteral` (#4648, below);
- `-WNAME` and `-Werror=NAME` of the more groups #4648 takes (`check_driver_tape_taken` in `c_checker_driver.c`:
  each one the full pipeline implements and prints for, probed against clang and `--no-tape` per name and shape,
  whose shapes the plain unit already leaves for or the variant checks with a bit - `-Waddress`, `-Wmost`,
  `-Wgnu`, `-Wmissing-format-attribute`, `-Wenum-conversion`, `-Wformat-security` and the rest), and the driver
  options with a value (`-Wframe-larger-than=`, `-Wlarger-than=`, `-Wlarge-by-value-copy=`, `-Wundef-prefix=`,
  `-Wsystem-headers-in-module=`), for which the full pipeline prints nothing whatever the value;
- a GNU range designator leaves under `BUSTER_C_TAPE_WALL_GNU_RANGE` (`-Wgnu`, `-Wgnu-designator`, `-pedantic`;
  the plain unit writes it, as the full pipeline is silent there under `-Wpedantic`).

Any other `-W` option (`-Weverything`, `-Wshadow`, `-Wconversion`, `-Wimplicit-fallthrough`, `-Wsystem-headers`,
`-Wmissing-variable-declarations`, `-Wnon-gcc`, `-Wdouble-promotion`, the conversion family's, an unknown one) still
sends the unit to the full pipeline first; of those, `-Wshadow`, `-Wconversion`, `-Wimplicit-fallthrough` and the
others `pp_warning_unimplemented` names are the full pipeline's error. `-Weverything` turns on families the path has
no check for (missing declarations and the conversions, above all); `-Wsystem-headers` unsuppresses `-Wgcc-compat`
in clang's own headers (a differential over `tests/` differs on `tests/peak-rss.c` alone under it), whose shapes -
an attribute after a declarator - the path has no check for yet. With
`-Wall -Wextra -Wno-unused-parameter -Wno-sign-compare`, musl's `src/` is written at -Wall's 1,190 and `tests/` at 810;
the correctness row runs both. `tape_test_warning_errors` holds each kind of option to what it writes or leaves.

```sh
./build/compiler test-tape --differential --tape-ceiling 0 --tape-floor 806 tests -- "${H[@]}" -Wall
./build/compiler test-tape --differential --tape-ceiling 0 --tape-floor 804 tests -- "${H[@]}" -Wall -Wextra
./build/compiler test-tape --differential --tape-ceiling 0 --tape-floor 810 tests -- "${H[@]}" -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare
```

**-Wpedantic and -Wformat=2 (#4648).** What `-Wpedantic`, `-pedantic` and `-pedantic-errors` turn on, the plain unit
leaves for already where it meets most of it (a GNU line marker, a delimited escape, a cast to a union, `[[]]`
attributes, a range designator, a complex initializer's components, a `vla` folded to a constant). For the rest the
-Wall variant leaves, under one family bit (`BUSTER_C_TAPE_WALL_PEDANTIC`, on wherever the full pipeline's policy gives
any of them: `check_driver_tape_families` asks its checker's ids and the preprocessor's `pp_tape_pedantic_warnings`),
but in a system header's text, where clang is quiet: the front's checks read the file's flag, and the generator's leave
as reportable, so that the -Wall variant that reports, which knows each token's file, is quiet on glibc's
`f_handle[0]` and leaves elsewhere (`tape_wall_pedantic`):

- a unit without a token (`-Wempty-translation-unit`, its own bit, `BUSTER_C_TAPE_WALL_EMPTY_UNIT`, from the
  preprocessor's policy): `BUSTER_TAPE_WALL_FILE_TOKEN` at each file-scope token. The unit leaves as reportable, and the
  -Wall variant that reports says it (`tape_wall_say_empty_unit`): at the main file's end before a final newline, with
  that line and the caret, nothing shown of a file of no bytes. The driver asks it only where the warning isn't an error
  (`-pedantic-errors` makes it one);
- a directive between a macro's arguments (`-Wembedded-directive`), in the front (`front_directive`'s `inside`; wider:
  one a skipped group holds);
- GNU's `\e` in a literal, in the front's literal lexer;
- a cast of a record to a record (wider than clang's "C99 forbids casting nonscalar type to the same type": a vector's
  too);
- a zero-length array (`-Wzero-length-array`, `tape_cc_array_of`) and an empty record (`-Wgnu-empty-struct`,
  `-pedantic`'s);
- a name that isn't a constant's in a constant expression's operand a short circuit or a `?:` doesn't evaluate
  (`_Static_assert(1 || f(), "")`, `-Wgnu-folding-constant`): `tape_wall_folded`, from the name's hook, inside
  `tape_cc_constant` (`TapeWall.constant_dead`), but under `sizeof`.

`-Wformat=2` and `-Wformat-nonliteral` turn on `BUSTER_C_TAPE_WALL_FORMAT_NONLITERAL`: a format-checked call whose
format isn't a string literal leaves (`tape_cc_format_check`; wider than the full pipeline, which says
`-Wformat-nonliteral` and `-Wmissing-format-attribute` in fewer places than clang). The correctness row runs
`-Wpedantic -Wformat=2` over `tests/` (962) and c-testsuite's programs (198), and `-Wall -Wpedantic -Wformat=2` over
musl's `src/` (1,190, -Wall's own count), each at 0 differ; `tests/tape/pedantic/` has a unit each check leaves and ones
they write, an empty one among them, and `c_tape_wall_report_test_cases.inc` four empty units the reporting -Wall unit
says under `-Wpedantic`.

What -Wall costs and gains, and the counts of the corpora it takes, are in [the design](../tape-path.md#-wall-4250).

## What the path says (#4403)

#3817's step 4 is the path's own diagnostics. Its first slice is one family, the one musl's build meets most:
`-Wshift-op-parentheses`, which `include/endian.h`'s `__bswap32(__x)+0ULL<<32` gives 236 of musl's 1,355 units, all
of which the path left to the full pipeline for it and now writes ([the design and the
measurements](../tape-path.md#what-the-path-says-4403)).

- **The plain unit** (`c_tape.c`) is unchanged but for one word: where the first thing it leaves a unit for is a
  shift whose operand is a `+` or a `-`, and no other rule of that reduction holds, it sets `Tape.bail_reportable`
  (`tape_cc_precedence_check`, cold), which the entry hands the driver in `CTapeRequest.out_bail_reportable`.
- **The driver** then compiles the unit again by the reporting variant (`c_tape_try_compile_r`), where the command
  is a `-c`, a `-S` or a link of one C file whose diagnostics have the default layout
  (`check_driver_tape_reports`: carets and the gutter's line numbers, the count after, no `-ferror-limit`,
  `-Wfatal-errors` or `-W` option). The variant says through `CTapeRequest.say`, once, before it writes the object;
  the driver keeps the text and prints it when the unit is the path's for good (after a link's unit linked), so a
  unit that leaves after all prints the full pipeline's text alone. Each unit of a `-c` of several files asks
  likewise (`check_units_tape`). **With `-g` (#4613)** the same retry runs the reporting variant with debug
  information (`c_tape_rg.c`, `c_tape_try_compile_rg`) in place of `c_tape_r.c`: a plain `-c -g`, an `-S -g` of one
  file and each unit of a `-c -g` of several files, whose object is the `-g` unit's under `-w`. A `-Wall` command
  with `-g` never reaches the path, and a link with `-g` stays the full pipeline's, so neither asks for it;
  `--tape-stream` doesn't either.
- **The reporting variant** (`c_tape_r.c`, `BUSTER_TAPE_REPORT`) is the plain unit with three additions. Its front
  keeps two words a token of the window: its first byte's place in the text (`Tape.places`, none for a token an
  expansion or a directive made) and the inclusion it came from (`Tape.origins`, an index into `Tape.inclusions`:
  the file's name as clang spells it, its text, the `#include` that entered it). Its generator counts, where the
  plain unit leaves, what the full expression has to say (`tape_report_pending`) and goes on. And at the full
  expression's end `c_tape_report.c` looks at its tokens again, finds each shift's operands and their roots as
  clang's tree has them, and writes the warning and its note in clang's layout. It takes no piped front (the
  pipe's windows carry no places) and lexes no segment straight into the tape.
- **What it leaves**, each with the reason `a warning the reporting variant can't say exactly (...)`: a token of
  the warning that a macro's expansion wrote (clang's notes there name the expansion), a range over more than one
  line, a line with a byte past ASCII or a control character, a file with a `#line` or a `#pragma GCC
  system_header`, any `#pragma` that maps diagnostics, a full expression with a brace in it (a statement
  expression, a compound literal, a braced initializer) or with a keyword but `sizeof`, `_Alignof` and a type's,
  one of more than 512 tokens or 32 shifts, a shift outside a full expression the window keeps (a `for`'s third
  clause, which is read again after the body), and any full expression where the look finds another count of
  operands, of `>>` or of right operands than the generator counted. A unit with another warning after the shift's
  leaves for that warning as the plain unit would.
- **System headers** say nothing, as with clang: the warning is counted and skipped.

`test-tape` holds it (`c_tape_report_test.c`): 50 units the plain unit must leave as reportable and write under
`-w`, each then compiled by the variant at the path's window sizes and the tests' three, which must say clang
23.1.4's frozen standard error for the unit (`c_tape_report_test_cases.inc`: both operands, nested and chained
shifts, constants written as bit patterns (`TAPE_INT_PATTERN`, #4407), casts and typedef casts, a typedef's name shadowed by an object, sizeof, calls, subscripts, members, every
statement that holds a full expression, tabs, a five-digit line, headers three inclusions deep, a system header's
silence) once, and write the object the plain unit writes under `-w`, byte for byte; 9 units the variant must leave,
each for its reason, having said and written nothing; and a unit named without a directory, in a child process
that changes to its directory, whose header clang names `./beside.h`. The differential's row covers the driver:
`tests/tape/reports/` has two units the path now writes and says (one behind an include stack) and one it leaves (a
macro's expansion), and musl's `src/math` with its build's options (392 files, 335 the path's, 199 of them said,
0 differing; four seconds on one CPU) has the header the family came from; each is held to the full pipeline's bytes
and to `--tape-pipe`'s, whose windows for a said unit are the plain unit's read. `test-tape --assembly` holds a
said unit's `-S` to print what `-c` prints and its text to the `-c` object.
