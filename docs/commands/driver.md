# driver

Run commands and resolve source paths from the repository root. Follow the
[shared agent rules](../../AGENTS.md), including the 9700X lock and `cores`
requirements. [Command index](README.md).

## Module overview

- `src/buster/compiler/main.c` is the executable entry point: its commands, and
  for anything else the semantic driver (`run_check_command`, in
  `c_checker_driver.c`): `./build/compiler [--scalar] -fsyntax-only [-E's
  options] file.c` preprocesses, parses and checks the file and prints the
  diagnostics as clang does, with exit status 0 for a unit without errors and
  1 otherwise; `-c [-o file.o]` also writes the object, its functions through
  Tier 0 ([the checker guide](../../docs/c-checker.md)), and `-S [-o file.s]` its
  assembly in its place ([-S](#-s-1362)); and with none of them it
  links an executable (`-o`, `a.out` by default): its units' objects, kept in memory as `-c`
  writes them, with the C runtime's files and the libraries `-lNAME` names (found through
  `-LDIR`) by the foreign objects' link (`check_driver_mixed_link`, #5001), `--verify`
  checking every function's records with `x86_validate`, and `--tier1`'s IR after promotion and before the optimizer, which a release compile takes unchecked (#1379, [the boundaries](ir-optimization.md#verification-work-and-retained-analyses-1379)), `--node-window` consuming the first [reader-time native rows](lowering.md#compiling-with-the-window-2850),
  `--node-window-constants` folding [integer arithmetic inside an ordinary expression](lowering.md#integer-arithmetic-inside-an-ordinary-expression),
  `--node-bodies` taking [the function bodies the node machine's producer takes before the reader's walk](lowering.md#compiling-with-the-bodies-taken-2850), `--no-tape` (and `BUSTER_NO_TAPE`) bypassing [the tape path](tape.md), a plain `-c`'s first since #3820 (`c_tape.c`, tested by `./build/compiler test-tape`, #3743; [a plain -c's paths](#a-plain--cs-paths-3820)), `-g` going there too since #4262 (its second unit, `c_tape_g.c`, writes [its debug information](../tape-path.md#debug-information-3743); `--tape`, which asked for it before, asks nothing now), `--tape-pipe` (and `BUSTER_TAPE_PIPE` set to anything but `0`) being the path with [the path's front on a thread of its own](../tape-path.md#the-front-on-a-thread-of-its-own-3743) where the compile may run on two CPUs, to the same object, `--check-transitions`
  checking the expressions by #1050's memoized transitions (opt-in, each hit's
  action run too with `--verify`), `--lower-all`
  lowering every definition, referenced or not (#129's test option; `-c`
  lowers only what the unit's roots reach,
  `check_program_select`), `--selection-census` reporting on stderr, beside
  the unit's exact references, the candidates a selection before #2536's
  windows could take, by a walk from every root, a scan of the value nodes and
  the scan pruned of what no control evaluates, by the writer's dead arms and
  by the pass's own before the bodies' controls (step 2.2a), with their
  selections against the exact one and their cost (step 2.1's test option, no change to the
  object: [the design](../all-core-path.md#step-2-the-selection-after-the-windows)),
  and on lines of their own the builtins that pass reaches against the bodies'
  own, with whether the helpers and the runtime functions' preparation over
  each are the same (`selection-census-builtins`), and its initializers'
  plans, compound literals and asm statements against the controls'
  (`selection-census-statements`, step 2.2c.3's), and its left-out ranges
  against the writer's, with whether the lowering's locals over each are the
  same (`selection-census-ranges`, step 2.2c.4's),
  `--branch-truth-census` checking the bit before a branch condition's fold
  against the fold at every node of the unit, asked every way a condition is
  (#1340's test option, `check_cfg_decidable`: one line on stderr with the
  nodes and conditions the bit keeps and the fold decides, and `unsound`, the
  nodes with a clear bit that the fold decided or an observer heard, which
  fails the compile where it isn't 0; no change to the object),
  `--provisional-selection` numbering -c's code by that pass's selection, made
  before the bodies' loop and filled in after it, its extra symbols
  placeholders the object leaves out, its builtins, initializers' plans, asm
  statements and left-out ranges that pass's, the same bytes (step 2.2b's test
  option, which reports on stderr whether it served and its extra symbols;
  executables, `--lower-all`, a unit whose candidates keep an extra body, plan
  other helpers, list other statements or place other locals, and one whose
  target groups' states the candidates' references change take the exact
  selection), `--deferred-lowering` lowering by rooms that read
  none of the controls' totals and deciding each part's jump tables with its
  lowering, on one lane without `--tier1`, the same bytes (step 2.2c.3's test
  option: [the design](../all-core-path.md#step-2-the-selection-after-the-windows)),
  `--windowed-loop` lowering -c's provisional selection as the program's
  loop runs, each window's bodies' loop before its lowering, and writing its
  object after the tail, the diagnostics and the exact selection where the
  provisional selection serves and its emission went, the exact selection's
  emission after the loop otherwise, the same bytes and diagnostics (step
  2.2c.4's test option, implying `--provisional-selection` and
  `--deferred-lowering`, which reports on stderr whether its code served),
  `--parse-tile=N` parsing by tiles of about N tokens (4,096 by default), each
  a run of top-level declarations taken through every parser kernel before the
  next, 0 for the unit as one, the same tree ([the parser's tiles](../c-parser.md#tiles-2536),
  #2536; `--time-stages` reports `parse-tiles` and `parse-tiles-refused`),
  `--tier1` compiling each function Tier 1's pipeline
  takes by Tier 1 and the others by Tier 0 (`c_check_tier1.c`, both tiers'
  code the emission's `EmittedCode`, #1056, their unwind tables alike; with `-g`
  Tier 1's rows at the function's granularity, the Tier 1 guide's "Debug
  information";
  `--tier1-strict` fails qualification on an unsupported body rather than
  falling back, while resource and internal failures fail either mode;
  `--tier1-report` and `--tier1-refusals` say which step refused the others
  (`--tier1-work` and `--tier1-function-work` add the pipeline's instructions
  by part, [tier1-work](tier1-work.md))
  (`--tier1-sweeps=back`, an experiment's option, compiles the functions in
  its slice by the two-pass back end, [tier1-sweeps](tier1-sweeps.md))
  (and with `--verify`, how many functions' code its certificate proved,
  `code_certified`, or left for a shape it doesn't decode, `code_uncertified`),
  and `--tier1-no-rematerialize` compiles them without rematerialization,
  `--tier1-no-lifetimes` without their objects' lifetimes and
  `--tier1-no-inline` without expanding the unit's candidates' calls, which
  the report's `inlined` counts, or leaving functions without code, its
  `dead` (#1282, #2541), and `--tier1-no-hold` with every candidate's code
  made on its lane, none held for the last pass (the same objects): [the Tier 1
  guide](../../docs/tier1.md)'s "The C driver's `--tier1`" and "Inlining", and [Tier 1 failure
  outcomes](../../docs/tier1-outcomes.md)); `-O` flags set only preprocessor
  optimization macros, not the tier; Tier 0 is the default, and inlines the same calls: `--tier0-no-inline` keeps them, #1398's control; `--tier0-no-hold` makes each callee's code on its lane, none held for the last pass that leaves the dead ones out (the same objects); and `--tier0-inline-shapes` splices callees with several returns or a result in memory too (step 5, off by default), [the Tier 0 guide](tier0.md#inlining-always_inline-functions-1398)), `--emit-window=N` taking one lane's emission in windows of about N tokens, each window's lowering and code before the next one's, in memory the next one reuses (#2536's step 1; 2,048 by default, 0 one window as long as the unit: [function lanes](function-lanes.md#windows-2536)), `--id-order N` handing the unit's identifiers their
  ids in another order, on which nothing it writes may depend (#153's test
  option, `check_driver_id_order`, for each unit of a multi-file command too), and `-g` attaching DWARF of its functions'
  source lines (`c_check_debug.c`, #395), to the executable and with `-c` to the
  object (`ObjectOptions.debug`). Either output has its functions' unwind
  tables when clang's would (by default, unless `-ffreestanding` or
  `-fno-asynchronous-unwind-tables`: `predefines_unwind_tables`, the
  [unwind guide](../../docs/unwind.md)'s "The C driver's unwind tables").
  `-fno-omit-frame-pointer`, the last of it and `-fomit-frame-pointer`, keeps a
  frame pointer in every function by both tiers (`push rbp; mov rbp, rsp`
  first, rbp no value's register), and with `-momit-leaf-frame-pointer`, the
  last of it and `-mno-omit-leaf-frame-pointer`, in every function that calls
  (`predefines_frame_pointer`, #177: [the frame guide](../../docs/tier1-frame.md)'s
  "The frame pointer on request"); without it neither tier keeps one where its
  frame doesn't need one, at every `-O` (clang keeps it at `-O0`).
  `-fstack-clash-protection`, the last of it and `-fno-stack-clash-protection`,
  makes both tiers' frames of a page or more and their dynamic allocations
  touch each page below rsp before rsp passes it (`predefines_stack_clash`,
  #177: the frame guide's "Stack-clash protection on request"); without it
  neither probes, as clang's default.
  `-fpatchable-function-entry=N[,M[,SECTION]]`, the last one, as clang's
  driver reads and checks it (`predefines_patchable`, with its errors), gives
  every function without a `patchable_function_entry` attribute N bytes of
  NOPs, M of them before its symbol, and an entry in SECTION
  (`__patchable_function_entries` by default), by both tiers (#1447: the
  [object writer guide](../../docs/object-writer-and-linker.md)'s
  "Patchable function entries"). Either
  output's functions compile on lanes (#151, `check_program_emit_lanes`, the
  [lanes guide](../../docs/function-lanes.md)): by default as many as the bodies'
  tokens pay for, up to one per core of the CPUs the process may run on (under
  a finite `RLIMIT_AS`, at most one and one more per 512 MiB the limit leaves
  past what the process maps as it starts, #1118, `check_driver_address_lanes`),
  and with `--lanes N` N of them, at most one per CPU; the output is one lane's,
  byte for byte. Those lanes are the command's session's (#905,
  `lane_session_run`, `check_driver_run`): started once, after the options and
  before any source is read, as many as the command may take (one per core of
  its CPUs, or `--lanes N`, at most `--worker-budget N`), none for one source
  without code to emit (`-fsyntax-only`), and by default for one source with
  code only once it is preprocessed, if it has the tokens to pay for a second
  lane (#1444, `BUSTER_LANE_SESSION_ON_DEMAND`, `check_driver_start_lanes`), so
  that a small file's `-c` creates no thread; lane 1 counting the cores in sysfs
  (`BUSTER_LANE_SESSION_PER_CORE`, `lane_core_count`) and creating the others
  while lane 0 starts the command (`BUSTER_LANE_SESSION_LAZY`; lane 0 learns
  how many it asks for at its first wide part, `lane_session_asked`, and how
  they started, `lane_session_settle`), and kept parked until the process exits;
  the jobserver's slots are taken per wide region, never at the start, an
  emission short of its lanes taking more as other recipes give theirs back
  (#673), and lanes that can't start leave the command on one. For a reproducible experiment,
  `--lanes N --lane-cpus C0,C1,...` pins lane i to CPU Ci using exactly N distinct CPUs in the current affinity mask.
  It rejects malformed lists, unavailable CPUs, nested sessions, reduced capacity, and failed pin or thread start.
  Pinned sessions start eagerly, unlike the default lazy path. With `--time-stages`, each lane prints `lane-pin` with its
  index, expected CPU and observed CPU; those diagnostic system calls and output are not uninstrumented timing samples.
  A source command whose lanes created no thread leaves its address space's teardown to a helper as it exits (#1444,
  `lane_exit_helper_start`, called last in `main_source_command`): its streams flushed and every descriptor closed, it
  starts a process that shares its address space and nothing else (`clone3`'s `CLONE_VM`), which ends as it does
  (`PR_SET_PDEATHSIG`), so that its parent's wait returns before `exit_mmap` runs. By default only where PID 1 reaps
  orphans (`lane_exit_reaped`: it blocks, ignores or catches `SIGCHLD`), since one that never does would keep each
  helper as a zombie; `BUSTER_EXIT_HELPER=1` starts it wherever it can, `=0` never, and a sanitizer build never does.
  The exit status, the output's bytes and the exit handlers are as without it. As it exits, the command reads a page
  that only a huge page of the executable's code maps (`lane_exit_probe`, a read timed by the time-stamp counter, no
  system call where it is mapped); where none maps it, the helper, once the command has gone, looks at how the process
  mapped the executable's code and read-only data and asks the kernel for huge pages of the 2 MB ranges it used
  (#2873, `lane_exit_look`; `BUSTER_EXECUTABLE_HUGE_PAGES=0` turns both off): the
  [build guide](build.md#the-executable-in-huge-pages) has what that takes and saves.
  `BUSTER_ARENA_POOL=DIRECTORY` has the command's arena, its output's and its scratch keep their pages in a file of
  the directory from one compile to the next (#2850, warm arenas: `lane.c`'s `arena_reserve_warm`), so that a compile
  finds them resident where the kernel would clear fresh ones: 7.3 ms of sqlite3.c's 113 on the 9700X, with the
  directory on a tmpfs mounted `huge=always`. Off unless the variable names a directory; a file that can't be claimed (another process
  holds each, the directory is on no tmpfs or on one that gives base pages, the file is another user's or open to
  others) leaves the command as without it, and so does a tmpfs that runs out of room, from the commit it refuses on.
  The object and the diagnostics are the same either way. [Arena memory](../arena-memory.md#warm-arenas-2850) has the
  claim, the slots and what the files hold, and the tests' switches (`BUSTER_TEST_ARENA_FILL`,
  `BUSTER_TEST_ARENA_BASE_PAGES`).
  The checker reads
  a unit in source order; `--deferred-bodies` reads its function bodies apart on
  those lanes too (#113's deferred reader, `check_input_deferred_compile`), where
  its bodies' tokens pay for four lanes or more (two with `--lanes N`) and no
  body dominates the unit (#1668), with
  source order's result, and `--no-deferred-bodies` undoes it: the [lanes
  guide](../../docs/function-lanes.md)'s "The checker's bodies on lanes" has why
  it is off by default. An executable carries the program's symbols in `.symtab` (but `.L` labels; with
  `-g`, its DWARF units' functions'). With several source files (#152,
  `c_checker_units.c`, the [translation units guide](../../docs/translation-units.md))
  the units compile on lanes instead, one unit a lane at a time, with lanes
  past the units as their sources pay for and the lanes without a unit left
  taking the units' functions' parts (#777; `--lanes N` then counts those
  lanes), each from preprocessing to code as alone
  (`check_driver_unit`), and their diagnostics are printed in the command
  line's order: `-fsyntax-only` checks each, `-c` writes each one's object in
  the current directory as clang names it (`-o` refused), and the link keeps
  each unit's object in memory, as `-c` writes it, and links them with the C
  runtime's files by the foreign objects' link (`check_driver_mixed_link`,
  #5001), with `-g` of their DWARF units, one each (#779), as it links one
  unit's object. A lane's units skip the file-scope declarations its
  earlier units read silently and purely and that their own code doesn't reach
  (#2531, `--attested=on|verify|off`, on by default but with `--scalar`, `-g`
  too: the [translation units guide](translation-units.md#attested-declarations---attested-2531)).
  `--attested-memo=DIRECTORY` keeps their memo across processes, in a file
  of that directory for the compiler's build and the command's options, so
  that a command of one source file skips what earlier commands learned too
  (opt-in, step 4).
  `./build/compiler parse
  [-fsyntax-only] [-E's options] file.c` is the parser's driver
  alone (`run_parse_command`, in `c_parser.c`). With no file each prints its
  usage and exits with status 1. It
  includes most of the compiler and all of its tests, and `build.sh` compiles
  it as eleven translation units: `main.c` itself, the driver's unit, and each
  `main_unit_*.c`, which names a unit and includes `main.c`. Every unit reads
  all of `main.c`, so each has the whole file's diagnostics, but emits only its
  own commands' code: each branch of `main_command` first tests its unit, and
  clang emits no static function that only other units' branches reach. A new
  command's branch names its unit. The modules that several units' commands
  run compile in one unit alone, their home, which the others call (#270): the
  lexer in the driver's unit, the preprocessor and the parser in the front
  end's, and the linker's modules (`import.c`, `runtime.c`,
  `bind.c`, `dynamic.c`, `executable.c` and `snapshot.c`) in the dynamic PIEs'
  unit; and `ir_source_test.c`'s `ir_source_prepare`, the check and emission
  that `test-ir-source` and `benchmark-ir-source` run before the IR, in the
  checker's unit, whose commands run in the backend's (#784). Their entry
  points that other units call take the module's macro (`BUSTER_LEXER_ENTRY`,
  `BUSTER_PREPROCESSOR_ENTRY`, `BUSTER_PARSER_ENTRY`, `BUSTER_LINKER_ENTRY`,
  `BUSTER_IR_SOURCE_ENTRY`) instead of `static`: `main.c` defines it as nothing
  in the home, and elsewhere as an inline definition that is never inlined,
  which clang doesn't emit, so that neither the entry point nor what only it
  reaches compiles there; a unit without `main.c` (a benchmark's) gets
  `static`. A command then runs in two units' copies of the code, so a home
  must share no static variable with its callers' units: `main.c`'s units share
  one lane context (`lane.c`), the x86 encoder's templates
  (`x86_64_encoder.c`'s `BUSTER_X86_SHARED`) and Tier 1's selection tables
  (`tier1_select_burs.c`'s `BUSTER_TIER1_SHARED`), and `./build.sh check-call-graph`
  reports any variable a command reaches in two units ([Call graph check](call-graph.md#call-graph-check)). A
  function to home is a module's entry point that several units compile, coarse enough
  that a call from another unit costs nothing, which keeps its state in its
  arguments. On the 9700X the checker's unit, the longest, took 27.0 s alone
  and all of the build's 40.0 s before the homes, which removed 13% of the
  functions the units compile. The build waits for its largest unit, so keep
  the units balanced: the
  types unit, which had grown to hold the checker, took 2.5 times as long as
  any other until it was split into the types, checker and checker builtins
  units. A test runner that calls each section once (`run_checker_tests`)
  marks the sections `noinline`, which keeps clang from inlining them all into
  one function that its optimizer takes superlinear time over. The checker's
  own sources (not its tests or the builtins' actions) are included between
  `#pragma clang section text = ".text.buster_checker"` and its reset, a
  section that starts on a page, so that code compiled before them doesn't
  move the driver's hot loops in the instruction caches (#502,
  `docs/profiling.md`'s "Placement"): a new one goes there too. The checker
  unit's own tests (`c_checker_test.c` with the sections it includes, and its
  commands' other `*_test.c`) are included between `#pragma clang optimize
  off` and `on` (#681). On the 9700X, the measured `716c980d` to `4ce693ad`
  pair's checker-unit mean fell from 33.7 to 27.35 s; compilation-phase wall
  time fell from 33.7 to 28.5 s (two builds per role, excluding final linking
  and remaining script overhead). One SQLite compile hold, 21 runs per role,
  observed +0.10% median wall, +48,704 instructions (+0.00353%) and +380 KiB
  peak RSS. Four added eager libm imports and layout changes were not isolated
  from each other; this is no general runtime-neutrality claim or timing of
  later heads. [The frozen record](https://github.com/buster14a/buster-performance/tree/db74207d9a1a5bd6b59742afc25d53d5e2e03c68/docs/measurements/checker-unit-build-681-2026-10-28)
  retains the original controller's limitations and correctness scope.
  No benchmark's timed code calls these tests.
  A new test of the checker's goes inside them; a test whose own code is its
  time (a fuzzer's loop, an interpreter) doesn't.

## A plain -c's paths (#3820)

A plain `-c` of one C file goes first to [the tape path](tape.md) (`c_tape.c`,
#3743), which leaves the unit to the full pipeline, writing nothing, wherever
its result could differ: a construct it doesn't compile, and anything the full
pipeline would print. A compile's standard error and exit status are therefore
the full pipeline's alone; the tape path only writes the object sooner. One
kind of warning the path says itself (#4403, #3817's step 4): a unit it left
for `-Wshift-op-parentheses` alone is compiled again by its reporting variant
(`c_tape_r.c`, `c_tape_try_compile_r`), which says the warning as the full
pipeline does, byte for byte, and writes the object; the driver prints what it
said once the unit is the path's for good, and what the variant can't say
exactly it leaves to the full pipeline as before ([What the path
says](tape.md#what-the-path-says-4403)). That is a plain `-c`, `-S` or link
of one C file, with the diagnostics' default layout (no
`-fno-caret-diagnostics`, `-fno-diagnostics-show-line-numbers`, `-ferror-limit`
or `-Wfatal-errors`); with `-g` the reporting variant with debug information
(`c_tape_rg.c`, #4613) does it for a `-c` and an `-S`, and a link with `-g`
stays the full pipeline's below. `-Wall` without `-g` goes to the path's -Wall variant
(`c_tape_w.c`, #4250, [its section](tape.md#-wall-4250)), as do `-Wextra`,
`-WNAME` of a group -Wall or -Wextra holds and `-Wno-NAME` of a known group,
each family leaving the unit only where the full pipeline's policy turns it on,
and a unit it leaves for an unused parameter (or `-Wshift-op-parentheses`) is
compiled again by the -Wall variant that reports (`c_tape_wr.c`,
`c_tape_try_compile_wr`, #4647), which says those as the reporting variant does; `-Wpedantic`, `-pedantic`,
`-pedantic-errors`, `-Wformat=2` and `-Wformat-nonliteral` (#4648) go to the -Wall variant too, with their checks,
and an empty unit's `-Wempty-translation-unit` is said by the -Wall variant that reports; the more groups #4648
takes (`-WNAME` and `-Werror=NAME` of `check_driver_tape_taken`'s list, each probe-verified implemented and
printed-for, their shapes left for by the plain unit or a family bit) and the driver options with a value
(`-Wframe-larger-than=` and its kin, which the full pipeline prints nothing for) go there too;
the options that only change a printed diagnostic's severity (`-Werror`,
`-Wno-error`, `-Wno-error=` of a known group, `-Werror=` of a group -Wall or
-Wextra holds) leave the path its units. Any other `-W` option but `-w` sends the unit to the
full pipeline before the path reads it, as do the options the driver lists beside the path's call
(`c_checker_driver.c`). `--no-tape` (and `BUSTER_NO_TAPE`) sends the unit to the
full pipeline alone, the control the tape path is compared with. `-g` goes to
the tape path as a plain `-c` does (#4262), whose second unit, `c_tape_g.c`,
writes [its debug information](../tape-path.md#debug-information-3743). The
options that ask for source lines at the level and in the DWARF buster writes
(`-g`, `-ggdb`, `-gdwarf-5`, `-gz`, ...) give both paths plain `-g`'s object;
the levels, versions, split DWARF and pubnames spellings it does not write
(`-g1`, `-g3`, `-ggdb1`, `-ggdb3`, `-gline-tables-only`, `-gmlt`,
`-gline-directives-only`, `-gdwarf-2`/`-3`/`-4`/`-6`, `-gdwarf32`/`-gdwarf64`,
`-gcodeview`, `-gsplit-dwarf`, `-gpubnames`, `-ggnu-pubnames`, #4909) are
refused as unsupported options, as are the options that would change the
DWARF's paths (`-fdebug-prefix-map`, `-ffile-prefix-map`,
`-fdebug-compilation-dir`, `-fno-dwarf-directory-asm`), so none keeps a unit
on the full pipeline. A link with `-g` stays the full pipeline's. A name the unit defines but no atom defines externally
and no fixup refers to (a call of an `always_inline` C99 inline definition
Tier 0 spliced, #4700), is dropped from the unit's link, unnamed and weak, when
its sections are placed (`check_program_sections`), as `-c`'s object omits it
and clang's does; a name the unit only declares keeps its binding, referred or
folded away, and fails the link where nothing defines it.
Its third, `c_tape_stream.c`, writes typed streams and no object ([tape-stream](tape-stream.md), #4191): no
command compiles by it yet, and `test-tape-stream` compares its streams with the lowering's.
`BUSTER_TEST_TAPE_BAILS=FILE` appends the reason the path leaves a unit, and
`BUSTER_TEST_TAPE_PIPED=FILE` the windows a compile by `--tape-pipe` took
through the pipe, whose thread such a compile starts before the unit's first
window ([the tape guide](tape.md)).
An object the tape path can't write (its directory missing, its device full)
goes to the full pipeline, which fails to write its own and ends the compile
with status 1 and `error: could not write object file PATH` (#4217);
`test-checker-driver`'s
`check_test_driver_unwritable_object` compiles both cases with the path and with
`--no-tape` and holds each to that line.
`-S` of one C file goes to the path too (#3817's step 2), with `-o -` and
without `-masm=intel`, and prints the object the path made
([-S on the tape path](#-s-on-the-tape-path-3817)).

A `-c` of several inputs (#3817's step 2) sends each of its C source files to
the tape path too, on the lane that takes the unit (`check_units_tape`,
`c_checker_units.c`): the path writes the unit's object, its plain `-c`'s byte
for byte, and makes its dependency rule there, with none of the lane's own
setup. A unit the path leaves is compiled by the full pipeline on that lane,
alone, as it was before (a unit left for a warning the reporting variant
says is compiled again by it on that lane, with `-g` by the reporting
variant with debug information, #4613); preprocessed, assembly and object inputs are the full
pipeline's as before. The command's standard error (the units' diagnostics, in
the command line's order) and its exit status are therefore still the full
pipeline's. The options that send a plain `-c` to the full pipeline send these
commands there whole, but `--lanes N`: of one unit it asks for the full
pipeline's lanes, of several it is how many units compile at once, by either
path. `--tape-pipe` is a plain `-c`'s alone. `-S` of several files and
`-fsyntax-only` are the full pipeline's. `test-check-units`' tape section
([the guide](translation-units.md)) holds these commands to today's output and
to each unit's own object.

A command that links (#3817's step 2) compiles its C source files by the tape
path too, and links the path's objects by [the foreign objects'
link](foreign-driver.md), which reads them where the path leaves them in memory
(`CTapeRequest.object_memory`): no object file is written.

- **One C file** is compiled before the command's session starts, and its
  object linked on the calling thread alone (`check_driver_tape_link`), so the
  command pays for no lanes.
- **Several C files** go to the path in a round of the lanes of their own
  (`check_units_tape_lane`). If the path takes none, the command runs as it
  did before. Otherwise the full pipeline compiles the units the path left to
  objects, as a link with an assembly file compiles its C units, and the
  foreign objects' link takes them all in the command line's order.
- A command whose link was the foreign objects' already (an assembly, object or
  archive input, `-shared`) tries the path for each C unit on the lane that
  takes it, as a `-c` of several inputs does.

The command's result stays the link's it had. The units' diagnostics are the
full pipeline's, in the command line's order. The link of the path's objects
prints nothing: where it fails, the command links again the way it did
before the path, with `--no-tape`'s units and without printing the units'
diagnostics a second time, so the link's errors and the exit status are that
link's (`check_driver_units`; `BUSTER_TEST_TAPE_BAILS` gets the line `a link of
the path's object that failed`, or `objects`, for it). Three rules keep a link of the path's
objects from passing where the kept links' fails:

- A unit the kept links refuse (file-scope assembly's section group that no
  global symbol keys) is refused in this link too (`CheckUnitsKept.keyed`).
- A kept link needs every function and object its unit's code names, also
  where the emission folds the code away (`if (&f)`, `!!f`), while the unit's
  object names only its relocations' targets. A unit the path left gives
  those names to the link as `-u`'s (`check_units_keep_required`).
- The full pipeline's object refers to a symbol whose address the unit takes
  and discards (`(void)f;`); the path writes nothing for it. In a link's unit
  (`CTapeRequest.linked`) the path leaves the unit unless its object defines
  or refers to the symbol (`tape_cc_keep_symbol`). Code that isn't kept
  is no such use (`sizeof`'s operand, a constant condition's other arm, a
  constant initializer, whose reader keeps the address): neither path's
  object refers to the symbol there. A hint's operand (#4207) is: the path
  writes nothing for it and the full pipeline evaluates it, so a symbol an
  address, a read or a pure call there names is kept the same way. The
  symbols wait for the unit's end in
  one vector of 16; a unit with more that its object neither defines nor
  refers to, all at once, leaves.
- `-shared` without `-fPIC` or `-fpic` is the full pipeline's (#4723): its
  link refuses the units' absolute and PC-relative references to preemptible
  names, as GNU ld refuses clang's objects, while the path's objects reach
  every external name through the GOT and the PLT whatever `-fPIC` says.

The path's object may refer to more than the full pipeline's (dead code, an
uncalled static function's body): such a link fails and is linked again, as
above. The executable names the kept links' program interpreter
(`BUSTER_DYNAMIC_INTERPRETER`), not the one libc.so's script names, which a
command of mixed inputs has as before. A link with `-g` is the full pipeline's, and so is one
C file with `--lanes N` above 1, which asks for the full pipeline's lanes.
`test-check-units`' tape links ([the guide](translation-units.md)) hold these
commands to today's.

`test-tape --differential` (#3818, [the guide](tape.md)) compiles every C file
under some directories both ways and holds the two to the same exit and bytes;
`tests/direct/` keeps the cases #3577 to #3718 wrote for the path the tape path
replaced, compiled by that comparison over `tests/`.

The fused direct compiler (`c_direct*.c`, #2850), a plain `-c`'s first path from
#2850 to #3820, was deleted when the tape path took its place: no unit of
tests/, c-testsuite, Lua, musl or SQLite was left to it alone (#3820's survey),
and [the tape path's measurements](../tape-path.md) record the two paths
against each other. Its design history (#3577's diagnostics, #3703's sink, image and join) is in git before
#3820's merge.

## Build-system integration (#1113)

Dependency files (`-M`, `-MM`, `-MD`, `-MMD`, `-MF`, `-MT`, `-MQ` and `-MP`),
buffered standard input (`-`), the explicit `-static`/`-static-pie`/`-pie`/`-no-pie`
link modes (`-no-pie`, #1503: a position-dependent dynamic executable, with
Clang's precedence; `c_driver_no_pie_test.c` compares its links with clang and
GNU ld's), stderr-only `-v`, and the common `-print-*` and numeric-version
probes are handled by the driver. `c_dependency_driver.c` owns dependency
collection, naming and publication; `c_driver_information.c` owns the
information probes; `string8.h` is the bounded byte slice those modules share
with the preprocessor. The [CC driver guide](../../docs/cc-driver.md) records
the contract, publication guarantees and the remaining compatibility limits,
and `test-checker-driver`'s `c_driver_compatibility_test.c` exercises real
executable invocations against Clang and GNU Make.

## Option matching (#1444)

The loops that read a compile's arguments compare option IDs, not strings:
`main_information` and `main_preprocessing` (`main.c`'s routing),
`check_driver_command` and `check_request_scan` (the checker's driver),
`pp_parse_options` with `predefines_option` and `pp_take_family`, and
`pp_option_takes_value`. `c_option_table.c` lists each spelling they match whole,
or through an argument's first `=` (`-march=`, `-std=`), in `BUSTER_C_OPTIONS`,
sorted as `strcmp` orders them, each with a canonical ID, `C_OPTION_<name>`: the
spelling in capitals without its leading dashes, `-` as `_` and `=` as `EQ`
(`-fPIC`'s and `-fpic`'s say `BIG` and `SMALL`, `-L`'s and `-l`'s `DIRECTORY` and
`LIBRARY`, `-` is `STANDARD_INPUT` and `--` `END_OF_OPTIONS`). The spellings are
one contiguous struct of char arrays, whose offsets `offsetof` gives at compile
time, shared from the front end's unit like `x86_target_forms.c`'s data.
`c_option_find` looks an argument up once per loop, by binary search, and
returns its `COptionMatch`: the ID of its whole spelling (`exact`) and of its
spelling through its first `=` (`joined`). `exact == C_OPTION_X` holds exactly
where `strcmp(argument, "x") == 0` did, and `joined == C_OPTION_X_EQ` where
`strncmp(argument, "x=", strlen("x=")) == 0` did, since `x` has no `=`, so each
loop keeps its order of tests and its behaviour. Prefixes without a `=` at their
end (`-I`, `-MF`, `-Wl,`, `-fno-builtin-`, `-fptrauth`) stay character tests or
`c_option_starts`. A new option adds its spelling to the table in order;
`test-checker --requests` fails on one out of order.

The target's resolution names the predefined features by index
(`PredefinesFeatureIndex`, generated with the feature table: the preprocessor
guide's "The predefined macros"), where it looked fixed names up by binary search.
On the 9700X, against main at four code placements, the two take a compile's
user instructions down by 70,000 to 78,000 (12.8% of an empty `-fsyntax-only`,
12.3% of a one-line `-c`) and its user cycles by 4 to 8%, and by 260,000 to
270,000 with `-march=native`, whose host detection looked up each feature it
lists (−33% of its instructions, −9 to −12% of its wall time); `sqlite3.c` is
unchanged. In a one-line `-c` Callgrind counts 951 `strcmp`, 189 `strncmp` and
about 970 `memcmp` calls of option parsing and target resolution on main, and 2,
0 and 0 with them. The record: buster-performance's
`docs/measurements/option-ids-1444-2026-11-11`.
`test-checker --requests` checks the table (`c_option_table_test.c`): its order,
offsets and lengths, `c_option_find` against a linear scan on every spelling and
its neighbours, and every option form through the driver's routing as `main`'s,
in a child: joined and separate values, missing values, `--`, a value spelled as
an option, the forwarded `-W` forms, aliases, last-wins families, the predefined
macros that options set, the information probes and the refusals' messages.

## Warning option names

Unknown warning names produce the default-on `-Wunknown-warning-option`
diagnostic in preprocessing and C compilation (#1467). The complete ordered
command line determines its severity before any name is reported. `-w`,
`-Wno-everything`, `-Wno-unknown-warning-option`, group re-enabling, global and
group-specific `-Werror`/`-Wno-error` and fatal-error controls apply to this
diagnostic. A source pragma cannot suppress a command-line warning. Diagnostics
participate in the existing counters, error limit, summary and deferred-history
replay; promoted errors prevent object and dependency publication.

`c_preprocessor_warning_options.c` keeps the driver spellings separate from
the frozen `__has_warning` group catalog. It recognizes positive valued options
such as `-Wlarger-than=42`, its legacy `-Wlarger-than-42` spelling,
`-Wframe-larger-than=4096`, `-Wlarge-by-value-copy=4096`, `-Wundef-prefix=PREFIX`
and module-header controls. It also retains the legacy implicit-declaration
and `nonportable-cfstrings` spellings. An arbitrary `=VALUE` suffix is not
discarded: unknown names and unsupported spellings of known groups still warn.
Option operands and filenames after `--` are not warning options.

Recognizing a warning name does not implement its consumer or its parameter
semantics. `-Wa,`, `-Wp,` and `-Wl,` are classified as driver transports and do not become warning
names. This change adds no assembler or preprocessor forwarding. Optional
spelling suggestions are omitted because the existing catalog does not record
which Clang groups have diagnostics, which its suggestion search requires.

The original `c_driver_warning_options_test.c` cases run through
`test-checker-driver`'s real CC compatibility harness. They compare independent
expected diagnostic names, counts, severities and complete text with Clang
(omitting only its optional spelling hint), on `-E` and `-fsyntax-only` through
both kernels. They exercise policy ordering with the typo before and after the
controls, valid aliases and narrow lookalikes, long and repeated names,
transport/operand boundaries, and preserved objects and depfiles on promoted
errors. The behavioral references are LLVM revision
`7a941dfb2877a0b8cf30323fefa85ad019e0b0f5`,
[`Warnings.cpp`](https://github.com/llvm/llvm-project/blob/7a941dfb2877a0b8cf30323fefa85ad019e0b0f5/clang/lib/Basic/Warnings.cpp),
[`Diagnostic.cpp`](https://github.com/llvm/llvm-project/blob/7a941dfb2877a0b8cf30323fefa85ad019e0b0f5/clang/lib/Basic/Diagnostic.cpp),
[`Options.td`](https://github.com/llvm/llvm-project/blob/7a941dfb2877a0b8cf30323fefa85ad019e0b0f5/clang/include/clang/Options/Options.td)
and `CompilerInvocation.cpp`'s `addDiagnosticArgs`; no upstream implementation
or fixture is imported.

## Warning capabilities (#1365)

The explicit capability inventory in `c_preprocessor_warning_options.c` refuses
effective positive requests for these families until their consumers are complete:

| Warning options | Capability |
| --- | --- |
| `-Wconversion` | Partial: implemented constant/enum diagnostics do not cover the requested narrowing, sign and floating conversions. |
| `-Wshadow`, `-Wsign-conversion`, `-Wunused-macros` | Recognized; the requested warning analysis is unavailable. |
| `-Wmissing-prototypes`, `-Wmissing-variable-declarations`, `-Wstrict-prototypes`, `-Wnested-externs`, `-Wredundant-decls` | Recognized; the requested warning analysis is unavailable. |
| `-Wundef`, `-Wcast-qual`, `-Wpointer-arith`, `-Wswitch-enum`, `-Wvla`, `-Wimplicit-fallthrough`, `-Wcomma`, `-Wfloat-equal` | Recognized; the requested warning analysis is unavailable. |

For example, `-Wshadow` and `-Werror=shadow` fail with an error naming the
original option and missing family. This is a Buster capability refusal,
independent of source contents, warning promotion, error limits and `-w`.
It applies before source processing in preprocessing/dependency-only,
syntax-only and object commands, preserving existing outputs and dependencies.
A source diagnostic pragma cannot satisfy a missing command-line capability.

Disabling and demotion controls (`-Wno-shadow`, `-Wno-error=shadow`) remain
accepted. Demotion does not cancel an enabling request. A later disable of the
whole family or an ancestor cancels it: `-Wsign-conversion -Wno-conversion`
succeeds, whereas `-Wconversion -Wno-sign-conversion` still requests the rest
of the incomplete family and fails. `-Wno-everything` cancels preceding family
requests; a subsequent explicit request enables them again.

Broad positive groups retain Buster's documented delivered subset, including
`-Wall`, `-Wextra` and `-Weverything`. `__has_warning` retains its existing
recognition contract. This inventory covers the families named in #1365;
recognition of other names or valued options is still separate from a promise
of complete diagnostic coverage. Implemented subgroups such as
`-Wconstant-conversion` and `-Wenum-conversion` remain available independently.

`test-checker-driver` checks the refusal contract with independent family names,
enables, disables, promotion/demotion and ancestor ordering on both kernels in
`-E`, `-fsyntax-only` and `-c` modes. It also checks dependency-only commands,
stdin, deferred multi-lane requests, option operands, post-`--` filenames,
feature queries, source pragmas, preserved outputs and absence of new artifacts.
These fixtures assert Buster's refusal rather than claiming Clang emits it.

## Numeric driver options

The driver reads `--lanes`, `--worker-budget`, `--emit-window`,
`--units-memory` and `--id-order` as nonempty unsigned decimal words (#2786).
Leading zeroes are allowed. Signs, whitespace, base prefixes, trailing text
and overflowing values are refused before a source or output is opened; an
invalid occurrence still fails when another occurrence supplies a valid value.

| Option | Accepted range | Spellings |
| --- | --- | --- |
| `--lanes` | 1 through 64 | `--lanes N`, `--lanes=N` |
| `--worker-budget` | 1 through 64 | `--worker-budget N`, `--worker-budget=N` |
| `--emit-window` | 0 through 4,294,967,295 | `--emit-window=N` |
| `--units-memory` | 1 through 18,446,744,073,709,551,615 | `--units-memory=N` |
| `--id-order` | 0 through 18,446,744,073,709,551,615 | `--id-order N`, `--id-order=N` |

`test-check-lanes --numeric-options-only` runs the real driver through each
spelling on default and scalar paths, checks range boundaries and malformed
words, requires rejected commands to preserve an existing output, and compares
every accepted command's object with the ordinary command's bytes.
`--executable PATH` applies these same cases to a separate compiler binary.

## Response files

Source commands expand `@file` before information probes and selection of
preprocessing, compilation or linking (#1476). Arguments replace that word in
place, including after `--`; write `./@name.c` to name a literal source
whose basename starts with `@`. Nested paths and source/output paths use the
process's working directory. Utility commands, the private worker guardian and
libFuzzer retain their own arguments; Make's dry run reads no response files.

The byte grammar uses ASCII whitespace as separators, single or double quotes
to keep whitespace inside a word, and backslash to quote the next byte inside
or outside either quote. Quoted and unquoted portions join; empty quoted words
remain arguments. A bare `@` stays literal. There is no shell or environment
expansion. These are the GNU-style response-file conventions described in
[GCC 7.1's overall options](https://gcc.gnu.org/onlinedocs/gcc-7.1.0/gcc/Overall-Options.html);
malformed-input behavior is this driver's explicit refusal, not a claim of
complete GCC/Clang compatibility.

Expansion admits regular files only, at most 32 active files, 4,096 file
occurrences, 16 MiB of aggregate response bytes and 65,536 expanded operands.
Active device/inode pairs detect cycles, while repeated sibling files are
allowed and charged again. Missing/nonregular files, read errors, changed file
sizes, embedded NULs, unfinished quotes/escapes and exhausted budgets fail
before source/output access. Successful argument storage lives until process
exit, as the original `argv` does. The CC compatibility suite compares valid
cases with Clang and checks that refusals preserve an existing object.

## Mixed inputs

The implicit compile/link driver classifies each positional input before opening
it (#1120). `.c` and `.h` are C; `.i` is C that has already been preprocessed:
directives run, and tokens are not macro-expanded again. `.s` is assembly; `.S` is preprocessed
assembly. `.o`, `.a`, `.so` and versioned `.so.*` are linker inputs. Known
unsupported source suffixes, including C++ (`.cpp`, `.cc`, `.cxx`, `.C`, `.ii`
and C++ headers and module sources), Objective-C (`.m`, `.mi`, `.mm`, `.M`, `.mii`),
CUDA/HIP/SYCL, OpenCL, HLSL, LLVM IR (`.ll`, `.bc`), precompiled headers and ASTs,
Ada (`.ads`, `.adb`), Fortran and `.asm`, are diagnosed before any
source or output is opened (#1472). Other suffixes remain linker inputs, with
a warning; the foreign reader diagnoses their actual format.
`-x c`, `-x assembler` and `-x assembler-with-cpp` override the
suffix for following inputs only; `-x none` restores suffix inference. Joined
`-xLANG` works too. Stdin requires an explicit language at that operand.
A non-regular C or preprocessed-assembly source (`/dev/null`, a FIFO, `/dev/fd/N`)
is read to EOF once, like stdin. Include probes still refuse those files.

The `-E`, `-M` and `-MM` driver uses the same positional language classification:
`.S` and `-x assembler-with-cpp` enable assembly tokenization and
`__ASSEMBLER__` for that input alone; `.s` and `-x assembler` have no
preprocessing action. `-x c` overrides either suffix and `-x none` restores it.
A linker input has no preprocessing action either: as clang does, an existing
object, archive or unknown suffix is left unread with a `linker input unused`
warning, a missing one fails, and a known unsupported language (C++ and the
rest above) is refused before any output is written (#4220). `-l`, `-L` and
their operands, joined or separate, are accepted and unused (#4224); `-oFILE`
names the output as `-o FILE` does, here and in the compile driver (#4225).
Preprocessing stdin defaults to C. Option operands never select a language, and
after `--` every argument is an input filename. The shared option parser collects
per-input language records once, then each unit initializes its own preprocessor
from the command's common options and its recorded language. The single-input
`pp_parse_options` API retains its existing callers and default C behavior.
`test-checker-driver`'s compatibility cases check mixed language order, both
kernels, option boundaries and a `.S` preprocessing/reassembly execution round-trip.

C-only links are the foreign objects' links too since the direct path's
retirement (#5001). Every C driver link validates shared libraries'
references and version needs (#1590, #2910,
`ForeignCommand.library_versions`). A needed library's strong unversioned
reference requires a default library export or a surviving executable
definition with default or protected visibility; a versioned reference
requires an export at that version. An `--as-needed` provider is retained
unless the executable satisfies the reference or the referring library's
`DT_NEEDED` already names it. Unversioned retention waits for archive
resolution and COMDAT selection. Missing strong references are refused
unless a dependency is absent from the link, and the loaded libraries'
version needs are checked before anything is written. Weak references do
not retain providers or cause these refusals. Version needs that don't read
are refused as malformed input. When a `-lNAME` or `-l:FILE` request
selects a populated archive, the source command uses the mixed/foreign path
(#1470), so that archive gets the same lazy member selection and input ordering
as a positional archive. Empty archives keep the C command's route. The selection
keeps `-L` directory order and static runtime mode; named DSOs on an archive
link keep their named-search identity and as-needed state. `-no-pie`'s
mixed links use its runtime's startup files (`crt1.o`, `crtbegin.o`,
`crtend.o`) and write the same position-dependent executable through the
foreign resolver. Exact `-l:FILE`
DSO-only links stay direct, where the importer takes the file itself (#4197);
a static link refuses a shared library, as GNU ld does, and takes a script or a
relocatable object through the mixed path, as `-l:FILE` takes an object in any
link. No new runtime or
writer mode is introduced. `-c` and syntax checking do not resolve libraries.
Selected nonempty `.a` files also use the mixed path when they are GNU ld scripts
that name archives, as glibc's `libm.a` does; `-static` and `-static-pie` select
that file even when a shared library of the same name is available (#2548).

Mixed commands compile C and assembly on the unit scheduler's lanes, retain
their ELF objects in memory, and use the built-in foreign resolver and writer
with the discovered C runtime.
No host compiler/linker or temporary object files are used. Input order, `-l`
state, archive extraction, named sections, C DWARF and unwind records survive
this boundary. Each `.S` unit owns its preprocessing state on its lane, including
`-D`, `-U`, include paths and dependency output; it does not share the standalone
assembler command's static preprocessor. Dependencies publish only after all
units and the final link succeed. The foreign link reuses the command's worker
session and leases its active lanes from the same worker budget.

`-c` writes each C/assembly source's object and warns about unused linker inputs.
A linker input that doesn't exist fails `-c` and `-fsyntax-only` as it fails
clang, before any source or standard input is read (#4226).
An explicit `-o` requires at most one source, not at most one input; `-o -`
writes that source's object to standard output (#4221). `-mzvector` and
`-fzvector` are accepted, unused, when every source is assembly, as clang and
`-E` accept them (#4227); beside a C source they remain refused. Assembly
syntax checking does not write an object. The explicit `assemble` command keeps
its standalone options; preprocessing-only commands retain their own driver.
Existing unsupported C code-generation and linker options remain refusals.
The everyday link options go to the foreign link with their GNU ld effect
(#5039): `-Wl,--gc-sections`, `-Wl,-E`/`--export-dynamic` and `-rdynamic`,
`-s`/`-Wl,-s` and `-Wl,-S`, `-Wl,--no-undefined`, `-Wl,--dynamic-list=FILE`,
`-Wl,--version-script=FILE`, `-u SYM` (also `-uSYM` and `-Wl,-u,SYM`),
`-Wl,--whole-archive`/`--no-whole-archive`, `-Wl,--start-group`/`--end-group`
(the resolver searches every archive for every reference either way) and
`-Wl,--push-state`/`--pop-state` around them, in argument order. `-s` and
`-rdynamic` are the driver spellings of the `-Wl` forms. `-nostartfiles`,
`-nodefaultlibs` and `-nostdlib` leave the discovered startup objects and
default libraries out of that link, as GCC's do. An unknown `-Wl` option
stays a refusal by name, as #1123 made it.

```sh
./build/compiler main.c helper.o answer.s -o program
./build/compiler main.o libhelper.a -o program
./build/compiler -DBASE=40 main.c answer.S -o program
./build/compiler -x c unusual.s -x none helper.o -o program
./build/compiler -c main.c answer.s
clang -std=c17 -O2 -Wall -Wextra -Wno-unused-function -DBUSTER_DRIVER_MIXED_STANDALONE src/buster/compiler/c_driver_mixed_test.c -o /tmp/buster-mixed-test && /tmp/buster-mixed-test ./build/compiler clang
```

The mixed archive regressions include a needed library's versioned reference
(#2911). An archive between the referring library and its provider must stay
unloaded for that reference alone. Both reader paths at one and three lanes
check execution and defined dynamic symbols: an ordinary reference
still extracts, and a source definition or a member loaded for another name
still exports the unversioned definition that the library uses at runtime.
The named-library regressions (`c_driver_named_libraries_test.c`) link and run
libraries of one soname (#4194) as GNU ld does: a provider shadowed in the
round that needs it, a provider before a needed library of its name or
eclipsed in the round its referrer is followed (refused where the needed one
lacks the name), a version need checked against the needed library of its
name, a library shadowed in the round that needs it, whose versioned
provider stays unneeded, and a library's reference before an eclipsed library
of a name, unversioned and versioned, which needs it (refused after it); a
name another library's `DT_NEEDED` list names, as GNU ld's `on_needed_list`
takes it: the library's reference refused where only an eclipsed library
has it, a reference going to the needed library of the name, a regular
reference after a library's, one after a library's where a library
without `--as-needed`, or one needed in the same round, lists the name,
and a versioned reference, each needing no earlier library of the name; a reference refused where the
library loaded for the name lacks it; a library needed only for a later
library's reference listing nothing; a library's first reference needing
the first library of a name nothing lists, whose later namesake's
references load nothing; an archive member left out past an eclipsed library that a
later round needs, and past one for a later library that exports the name,
loaded past one GNU ld had dropped for a library's reference and a regular
one, and left out where its archive comes before the reference;
and a shadowed library without `--as-needed` keeping its name needed; the
providers of a versioned reference placed by a library a regular reference
before it roots, and by one placed two archive hops later, a library kept for
a reference an archive member after it defines, and a member settled past an
eclipsed library keeping the library that the reference retained meanwhile
out, and a provider for a versioned reference that the program, an archive
member before it, a library needed before it, or a member read two rounds
after it was placed defines listing no names, a later reference that such
a provider's list kept out decided again, and a provider after an unneeded
library that exports the name at another version still listing its names,
one an unversioned reference places staying placed though a definition
before it satisfies its versioned one, and a provider of a shared name
needed for a reference that an archive member after it defines, past a
lister nothing needs; a provider's list read in link order: one placed by an
unversioned reference in the rounds, for a later round's reference, and in
the unversioned providers' pass, one retained in the round a later reference
was followed, a reference that chose a library the list names by then
followed again, and one of a version that isn't its name's default listing
its names though the program defines the name; a namesake the list names
passed over for a later exporter, eclipsed or not, in the rounds and in the
unversioned providers' pass, and a choice the list makes stale twice
followed again each time, but not one the round needs for the program's
reference; seven references followed again four times each, a later one's
choice still followed again; and a reference keeping a listed namesake no
later library passes for, which a later round needs once a placed provider
that listed its name no longer is; an archive member past a namesake the
list names, which loads for a library's reference as GNU ld loads it, also
refused for its own undefined reference, without a later exporter, and
between two namesakes, but not past one an object's reference needs (#4630);
a provider with a name of its own needed for a reference that a later member
or object defines, and its own provider in turn (#4631); a library of a soname of
its own that a needed library's `DT_NEEDED` list names, passed over for a later
exporter or a member, left to the listing library without one, and needed
for a regular reference (#4652); a reference left to the
loader where the needed library of its name lists a library off the line,
where only a shadowed library has it, where the referrer's closure reaches
one, and in a `-shared` output, but refused where only another library
lists one off the line; a `DT_NEEDED` name taken for the file on the line by
that name, as given or as a `-l` search finds it, before a library whose
soname it is, refused or reaching one off the line; a
static link's `-l:` script naming a shared
library, refused needed or not, as GNU ld and lld refuse it, a script given
by path under `-static` and `-static-pie` taking its `-l` input's archive,
and an unneeded shared library given by path under `-static`, refused as
both refuse it; and script siblings by a `-L` directory with or
without a final `/` (#4195), `-l:FILE` (#4197) and repeated names (#4198).

The last command runs the focused original argv-level fixtures, also included
in `test-checker-driver`: own/Clang objects, object-only links, lazy archives,
shared libraries, runtime modes, scalar/multiple lanes and worker caps, parallel
`.S`, positional languages, stdin, compile-only output and failure preservation.


## -S (#1362)

`-S` writes each C source's assembly where `-c` writes its object: GNU as's
AT&T syntax, which assembles into the object `-c` writes (the assembly sink's
form contract, below), compiled by Tier 0 or with `--tier1` as `-c` compiles it.
Its output is `-o FILE`, standard output with `-o -`, and otherwise each
source's base name with `.s` in the current directory, as clang names it (`-o`
with several sources is refused, as with `-c`). `-E` with `-S` selects
preprocessing in either order. `-fsyntax-only` takes precedence over `-S`,
and `-S` over `-c`, whichever comes first, as clang's phases do. It
runs the compile `-c` runs, its diagnostics and their promotions alike, and
writes its file only after the unit's code and data are made: a unit with an
error, or one the sink refuses, writes nothing and leaves an existing file as it
was.

The emission keeps each function's records for it (`CheckProgramLanes.assembly`,
`CheckProgramCode.assembly_code`: copies of the records and branch columns in
the emission's output arena, after branch sizing) and runs the bodies in one
window (`--emit-window` is 0 under `-S`). Only assembly output requests these copies.

Inline statements placed as direct rows or asm bodies print with their
containing function (#2351). A template assembled whole retains its final
record boundaries and byte spans: ordinary instructions keep their symbolic
spelling, while the spans print their actual bytes, labels and relocations.
Matched instructions with symbolic fields retain their records too, so GOT
loads and signed absolute addresses keep their instruction relocations. The
listing preserves the alignment and compacted layout that `-c` publishes.

With `-g`, the assembly contains the same DWARF 5 section contributions as
`-c -g`, including the line program, scopes, address table, ranges and
variable location lists. Section offsets use symbolic `.long` directives.
Function and variable addresses use `.quad` directives referring to local
labels on their definitions. These references survive linking several units
and linking code or data in named sections.

Inline assembly, naked functions and file-scope assembly retain the matched
instruction records and final layout used by `-c`. Instructions use canonical
AT&T syntax, interleaved with labels, data, alignment bytes and symbolic
relocations. The constraint and integrated-assembler limits are the same as
for object emission. For inline assembly with integer constant inputs, `-S` preserves a single
`.ascii "…"` directive after operand substitution, including the literal text
that kernel build scripts extract. It retains the directive at the same
in-function byte span where `-c` places it. A single raw `->…` line is also supported.
The compiler emits it at the statement's instruction boundary so a script
can read it directly from the assembly listing. Both forms accept basic asm
or extended asm with no outputs, clobbers or goto labels.

Thread-local definitions keep their `.tdata` or `.tbss` sections and TLS symbol
types. Local-exec, initial-exec, general-dynamic and local-dynamic references
retain their relocation kinds, including the dynamic accessors' relaxation
prefixes. Multiversioned functions retain their implementations, dispatchers,
IFUNC symbols and resolver instructions. Section groups and GNU unique object
symbols keep their ELF identities.

A placed directive template uses a reserved byte span at its final position in the containing function.
The writer emits its bytes, symbolic fixups and extraction anchors in that order.

Generated unwind tables use `.cfi_startproc`, explicit callee-saved baseline rules, CFA and saved-register
directives at the final instruction boundaries, and `.cfi_endproc`. The
assembler may encode or share CIEs differently, so the round-trip comparison
checks each FDE's function range and unwind rules at every transition. It
still compares the other sections, symbols and relocations. Source-supplied
unwind tables retain their bytes and symbolic relocations. With `-fPIC`, their
references to defined global functions use local labels, as `-c`'s object
uses section symbols, so the resulting object links into a shared library.

Assembly and linker inputs beside the C sources remain refused, as do the
sink's unsupported shapes below. A refusal names the source and relevant
symbol. `-save-temps` is still an unknown argument.

The acceptance (`test-assembly-output --c-testsuite DIRECTORY --subset FILE`,
the inventory's row): each program of `tests/c-testsuite/subset.txt`, at Tier 0
and with `--tier1`, by this executable's `-S` and `-c`; GNU as's object of the
text must be `-c`'s by the form contract's comparison (below), and the program
linked from GNU as's object (`-lm` for the programs that call libm) must print
the expected output and exit 0. All 440 compiles pass, with `--option
-march=native` too. `--compare SOURCE` compares a source without a link (the
repository's standalone tools, up to 4,300 lines, pass at both tiers, with
`-march=native -O2` too), and `--option ARGUMENT` adds an argument to every
compile.

```sh
./build/compiler -S -o main.s main.c
./build/compiler --tier1 -S main.c -o - | less
./build/compiler test-assembly-output --c-testsuite build/c-testsuite --subset tests/c-testsuite/subset.txt
./build/compiler test-assembly-output --option -march=native --compare tools/ci/costs.c
```

### -S on the tape path (#3817)

`-S` of one C file goes to [the tape path](tape.md) as a plain `-c` does
([A plain -c's paths](#a-plain--cs-paths-3820)), the same options sending it to
the full pipeline, `-masm=intel` too; `-o -` is taken. Where the path takes the
unit, the text is the object the path made of it, printed back
(`c_tape_assembly.c`): the path hands the finished ELF file to the driver
(`CTapeRequest.object_sink`, `check_driver_tape_assembly`) in place of writing
it, and the writer reads it through the disassembler and prints it with the
sink's spellings. The tape path keeps no records or symbolic view to print
from; the object is what it makes, so the text is held to that object: clang
assembles it into the path's own `-c` object (its sections' bytes,
relocations and symbols, below). Section by section, in the file's order:

- each section's directive with its flags and type, its `.p2align`, and its
  section symbol as a local label (`.Lbuster.s` and its number), which
  relocations against the section name;
- each symbol at its offset with `.globl` or `.weak`, its visibility, `.type`
  and `.size`;
- code by the disassembler (`x86_64_disassembler.c`), each record the
  encoder gives back its bytes for in the sink's AT&T syntax
  (`assembly_instruction`): a relocated field as its symbol and addend
  (`name@PLT`, `name(%rip)`, `name@GOTPCREL(%rip)`, the TLS forms), a branch
  the path resolved itself to the label of the record it reaches
  (`.Lbuster.` section `.` record, `{disp32}` keeping its rel32), with the
  name of a function there after it as a comment, int3's padding as
  `.p2align 4, 0xcc`, and a switch's table, which the path puts in `.text`
  after its dispatch, as `.long` of each case's label less the table's;
- a record an assembler encodes otherwise whatever it is written as is its
  bytes, `.byte`, after a comment: the sink's escaped forms
  (`assembly_escaped`), and two that clang encodes otherwise where GNU as
  doesn't, a move between registers in the load direction (spelled with
  `{load}` in the comment: clang doesn't take the pseudo-prefix) and `xchg`
  between two registers (clang puts its AT&T first operand in ModRM.rm);
- data as the sink prints it: rows of `.byte`, `.string`, `.zero`, and
  relocated fields as `.quad`, `.long` (`-.` for a PC-relative one) or
  `.reloc` and the field's bytes; `.eh_frame` as its bytes and relocations,
  not `.cfi_*` directives, and with `-g` the debug sections the same
  way;
- `.comment` as `.ident`, and the symbols the unit names without defining them
  (`.globl`, `.weak`, their visibility and TLS type).

A code section's labels are found for the whole section at once (#4429), not
by a search for each branch. The decode makes a key for each resolved branch
that it spells and for each switch-table entry. The key holds the place the
branch or entry reaches above its source: the branch's record, or the entry's
index past the records. Branches come from a mask over 64 records' states,
entries eight at a time. A radix sort orders the keys by the place bytes that
vary. Its counting and scatter stay a key at a time, for the reason
`c_bindings_sort` gives (#2924). The sorted keys are merged with the records'
offsets by four interleaved cursors, each stepping over 16 offsets with one
compare. The merge marks each record reached as a label and stores each
branch's and entry's record; the printer reads them. The first symbol at a
record's start is found once, in the decode's symbol loop. The searches it
replaces, one over the records per branch and table entry and one over the
symbols per target, took 5.2% of `sqlite3.c`'s tape `-S` cycles with #4411's
table (4.7% and 0.6%). The sort, merge and keys take 0.9%. On the 9700X that
compile takes 0.945 of its time (5.8% fewer cycles) with #4411, and 0.975 on
main without it. Lua's units take 0.988 and 0.995; musl's 1,355 small units
don't move (0.999, 1.002). The record is buster-performance's
`tape-s-targets-4429-2026-12-07`.

What the writer can't print leaves the unit, with nothing written, to the full
pipeline, which prints its own `-S`; `BUSTER_TEST_TAPE_BAILS` names the
reason. Of `tests/`'s units two leave: an inline definition beside an
external reference of its own name, which the path's object holds as a local
and an undefined symbol of one name, and an assembler can't; and a section
named with a backslash (#4252, `tests/driver/hex_escape_recovery/valid.c`'s
`literal\x`), which GNU as and Buster's assembler read as an escape inside
quotes and clang reads as it is (outside quotes Buster's refuses it), so that
no spelling gives all three the name. `-S` costs a
plain `-c` one test of the request's sink.

`test-tape --assembly` ([the guide](tape.md#the-gates-3818)) compiles every C
file under some directories with `-c` and `-S`, both by default, and holds
clang's object of each `-S` text the path wrote to the `-c` object
(`c_tape_assembly_test.c`): each section of either in the other with its
type, flags, size, alignment and bytes, each section's relocations by offset,
type, target and addend (a local target as its section and offset, since an
assembler names it by its section's symbol, and a PC-relative one of the
path's to its own section applied to the bytes first, as an assembler
resolves it), and each named symbol with its binding, type, visibility,
section, value and size. `--assembler PATH` names another assembler. GNU as
takes the text too: `test-assembly-output --c-testsuite` hands its
programs' Tier 0 `-S` and `-c` to the tape path where it takes them, and all
440 compiles' GNU as objects are their `-c` objects.

```sh
./build/compiler -S file.c -o file.s && clang -c file.s -o file.s.o
./build/compiler test-tape --assembly --tape-ceiling 0 --tape-floor 511 --leave-ceiling 1 tests
```

## The assembly sink (#1362)

`src/buster/compiler/assembly_output.c` prints a unit of the link
representation as GNU as's AT&T assembly: the text `-S` writes ([the
design](https://github.com/buster14a/buster/issues/1362#issuecomment-6721142506)),
which describes the object `-c` writes. It prints from the symbolic emission
view (`AssemblyView`), never from the object: the link's atoms, symbols and
fixups, which hold every relocation's target and addend, and each `TEXT` atom's
instruction records as the emission sized and encoded them, with their branch
columns (`AssemblyCode`). Source assembly retains matched records at their
final offsets so code and data can share an atom. The existing byte-emitting
multiversion resolvers have a bounded record capture before object construction;
their relocation targets remain the link's symbolic fixups. It reads the
encoder's form table, the matcher's suffix widths and the disassembler's register
names, and changes none of them.

The form contract, which its tests hold GNU as to:

- **Instructions.** Each record in AT&T syntax, with the pseudo-prefixes GNU as
  takes to keep the record's own encoding where its default is another one:
  `{load}` on the integer instructions' load direction between registers (03,
  0B ... 3B, 8A and 8B) and `{load}` or `{store}` on the vector moves', `{evex}`
  where a VEX encoding would do, `{vex}` where an EVEX one would be GNU as's
  choice, and `{disp32}` on a rel32 jmp or jcc to a label or on a memory operand
  that requests a four-byte displacement. A size suffix only where the operands leave the width open (another form of the mnemonic reads
  the same registers but memory or an immediate of another width: `movl $1,
  8(%rsp)`, `fldt`, `cvtsi2sdl`, `vfpclasspdz`), as objdump prints them. A
  record GNU as encodes otherwise whatever it is written as
  (`assembly_escaped`: the encoder tests' `x86_assembler_prefers_another_form`
  in 64-bit mode, such as `81 /0` with an immediate an imm8 holds) is its bytes,
  `.byte`, after a comment naming it. A relocated field in such a record uses
  its symbolic data directive between the opcode and other literal bytes,
  preserving the selected instruction length and exact relocation.
- **Relocations.** A fixup is its target's name and its addend as the source
  writes it, never a field's bytes: a PC-relative field's addend is the link's
  plus the distance from the field to the instruction's end
  (`x86_fixup_distance`), which the assembler takes off again. A call is
  `name@PLT`, a GOT slot `name@GOTPCREL(%rip)`, an absolute immediate `$name`
  (R_X86_64_32, 32S or 64 by the instruction's field), an absolute displacement
  `name(%base,%index,scale)` (32S), and data `.quad name`, `.long name`, `.long
  name-.` and `.quad name-.`. TLS references use `@TPOFF`, `@GOTTPOFF`,
  `@TLSGD`, `@TLSLD` and `@DTPOFF` as required by the field. Data relocation
  kinds without an equivalent `.long` or `.quad` spelling use
  `.reloc ., R_X86_64_KIND, symbol+addend` followed by a zero field, retaining
  the exact ELF kind and addend. Buster's assembler accepts this current-location
  form, and diagnoses short, overlapping or nonzero fields.
- **Labels and names.** A symbol's label at its offset, under its own name
  (quoted where GNU as's plain names don't spell it, and wherever it has a `$`:
  a leading one is AT&T syntax's immediate and Buster's lexer splits names at
  any, #4736; `tests/assembly-output/dollar.c` runs reassembled), but an unnamed or
  temporary symbol's and each branch target's under a local `.Lbuster.` name,
  which no object keeps; a link with a name of that prefix, or two symbols of
  one name, is refused.
- **Data and sections.** Each atom in its section (its descriptor's, or its
  class's object section, `object_class_sections`), in atom order, after
  `.p2align` with int3 in code and zeros elsewhere, as the object writer fills
  its gaps; rows of `.byte`, `.zero` for runs of zeros and for zero-fill
  sections, and `.string` and `.ascii` in string pools. For a tentative
  definition selected by `-fcommon` or the `common` attribute, the writer emits
  `.comm name, size, alignment` with the alignment in bytes. The symbol keeps
  its visibility and the linker allocates its storage. The writer prints a
  patchable function's exact NOP sled around its function label, with a
  pointer to the sled's start in a writable linked-order table section.
  Buster's assembler and GNU as read those sections using `"awo"`, an
  associated label and `unique` to keep same-name entries distinct. The writer
  quotes section names with dollar signs. Buster's assembler also accepts a
  table whose name matches an ordinary symbol, a spelling GNU as 2.44 refuses.
  COMDAT and other section groups retain their signatures and member identities;
  `G`, `R` and `T` preserve group, retain and TLS flags. A `unique` identity
  separates same-name sections when their descriptors, object classes or groups differ.
  GNU unique objects use `.type name, @gnu_unique_object`, with the GNU OSABI
  in the resulting object, and IFUNCs use `@gnu_indirect_function`.
- **Unwind.** The final emission's frame rows become CFI directives at the
  corresponding code offsets. Only the generated unwind atom is replaced;
  imported source tables stay intact. Invalid frame ranges or transitions
  inside an instruction or relocation are diagnosed before output is published.

What the sink doesn't print yet it refuses with the reason naming it
(`ASSEMBLY_UNSUPPORTED`): section types or flags outside its descriptor contract,
code without retained records, unknown C runtime fragments, unique symbols
whose type GNU as cannot represent, and fixups GNU as can't spell where they
are. Source `.init` and `.fini` fragments with retained records are supported.
A view that contradicts itself (records that don't encode to
their atom's bytes, a symbol inside an instruction, a branch without a target, a
fixup off every field) is `ASSEMBLY_INVALID`, an internal error. An arena too
small for the text or the tables is `ASSEMBLY_FULL`; each failure leaves both
arenas as they were.

What a record prints of its form alone comes from a table with a row per form
(`AssemblyForm`, `assembly_form`, #4277):
- its AT&T mnemonic for each rm (the form's own, or a name from
  `assembly_renames`: the extension moves, the renamed mnemonics and the x87's
  reversals) and its length;
- the letters after it (movz's widths, the string instructions' l, a size
  suffix), on every record or only on those with memory;
- flags for an indirect jmp or call, `bnd`, the moves `{load}` and `{store}`
  weigh, an immediate operand, a VEX form that yields to its EVEX siblings, and
  an AT&T spelling;
- its operand count.

The C driver's executable has the table baked (`assembly_forms_initialize`,
83 KB of `buster_baked`, ["Baked tables"](../compile-time.md#baked-tables-590)).
Any other process fills a row at its form's first record, each row's state
ordering that between threads. Neither way takes memory from the unit's arenas,
which an explicit `--tape`'s small ones need. A register's name is an
eight-byte token (its bytes, then its length) that the process keeps per class
and number (`assembly_register`). A literal's length is known when compiled
(`BUSTER_ASSEMBLY_LITERAL`). An append of up to 64 bytes is a masked load and a
store into room the text pushes ahead on its arena (`assembly_room`,
`assembly_bytes`). Data's rows of sixteen bytes go through an AVX-512 VBMI kernel
(`assembly_byte_row`: the nibbles' digits by `vpermb`, the line's 80 bytes
gathered by two more).

On the 9700X, against the per-record string compares before it
([the record](https://github.com/buster14a/buster-performance/tree/main/docs/measurements/tape-s-forms-4277-2026-12-07)),
the tape path's `-S` went:
- for `sqlite3.c`, from 59.1 to 35.5 ms (951 to 542 million instructions);
- for Lua's 33 units, from 53.9 to 42.3 ms;
- for musl's 1,355, from 1,143 to 985 ms.

The full pipeline's `-S` of `sqlite3.c` went from 163.2 to 134.7 ms. Filling
the table in each process rather than baking it left Lua's units at 48.6 ms
and musl's at 1,125: every unit is a process, and a row's suffix rule scans
every form.

Per record the writer stays scalar. In `sqlite3.c`'s tape `-S` the record
printer (`assembly_instruction`, its operand loop and appends) is 17% of the
cycles, the decimal numbers (`assembly_signed`) 5% and `memmove` 0.3%, down
from 8.5%. Taking the digits and the other built bytes to the text from
registers, never through a buffer that a 64-byte load reads back, moved the
time by -0.4% (14 of 21 rounds faster) for 1.1% more instructions, so it isn't
kept. A vector form needs many records' bytes at once: each record's length
first, then its bytes at its length's prefix sum, which is the cut of the text
into chunks on lanes that the sink's header leaves to a later stage.

```sh
./build/compiler test-assembly-output [--cross-check] [--keep]
```

`test-assembly-output` (`assembly_output_test.c`, the assembler's unit) builds
units the way the emission does, from the assembler's matcher's records of Intel
text (independent of the sink's printer), sized by branch sizing and encoded by
the encoder: a unit of every piece the contract lists, compared piece by piece
with its expected spellings, and a small unit compared whole; each refusal and
invalid view by its reason; output arenas short of the text at lengths across
it, and scratch arenas short of the tables up to the first that holds them,
which must print the same text; and the data rows' kernel against libc's
formatting of random rows. Buster's assembler reads the program fixture's
printed source back and compares its ELF sections, symbols and relocations
with the object writer's. With `--cross-check`, GNU as assembles each printed
unit, and its object must be `object_build`'s object of the unit by the
assembler tests' comparator (`object_test_same_as`). An assembler can resolve a
PC-relative reference to a local symbol in the same section, such as
`call helper@PLT` to a static function. The comparator applies those
relocations in both objects before checking the bytes. GNU as also lists an undefined
`_GLOBAL_OFFSET_TABLE_` in an object with a GOT reference, which the comparison
skips. The patchable-entry fixture compares Buster's reassembled objects at
both tiers and GNU as's with `--cross-check`. It includes several table sections
with the same name and entries associated with different code sections. Each
reassembled program must link and run. A second fixture compares sections
named after functions with Buster's direct object emission, in both orders of
the table and the function definition. It also checks relocations to undefined
function and data symbols whose names match tables.
Then the form sweep: every form the matcher admits for a target of every
feature but the branches (whose targets are labels, the program fixture's), two
random records each, printed and assembled each in a 16-byte slot of its own,
must be the encoder's bytes; a form the installed GNU as doesn't know is counted
as skipped, and any other message of GNU as's fails its form. With binutils
2.42, all 4,474 forms' 8,948 records match (175 of them escaped), none skipped.
`--keep` keeps the sources and objects and prints the program's text.
