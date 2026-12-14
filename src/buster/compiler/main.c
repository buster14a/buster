// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The executable's entry point, main, which includes the backend toolkit (the x86-64 encoder, semantics, target tables
// and disassembler, the assembler, the object writer, the linkers and the executable writer) and all of its tests.
// build.sh compiles this file once per unit, in parallel, so that the build waits for the largest unit rather than for
// all of this code in one clang process (#270): main.c alone is the driver's unit, and each main_unit_*.c names another
// unit and includes this file. Shared interfaces and fixtures are read by their consumers; private implementation and
// independent tests stay with the units that use them, keeping their parsing and edit dependencies there. Each command
// first tests its unit (and an independent test's branch is included with its test), so the other units' branches fold
// to false. Clang emits a static function only once emitted code refers to it, and emits none of theirs. main, in the
// driver's unit, asks each other unit for the command in turn, then its own commands.
//
// The C front end and code generation (the tape path, the full pipeline, Tier 0, Tier 1 and the IR) were deleted from
// this tree (#5156); the wavefront engine (#4961) is the C compiler.
//
// The modules that several units' commands run compile in one unit alone, their home, which the others call (#270):
// the disassembler's decoder in the driver's unit, the target tables' data in the x86 unit, and the linker's (the
// runtime's import and binding, a PIE's inputs and the executable writer) in the dynamic PIEs' unit. A module's entry
// points take its macro (BUSTER_LINKER_ENTRY and the others, below) where its other functions take static: in the home
// it is nothing, so that they have external linkage there, and in the other units BUSTER_ELSEWHERE, which makes their
// definitions inline ones that are never inlined, which clang doesn't emit: their calls go to the home's, and the static
// functions that only the entry points reach aren't emitted there either. A unit without main.c, a benchmark's, has them
// static. A command whose code calls a home's entry point runs in two units' copies of the code, so a home's code must
// share no static variable with its callers' units: main.c's units have one lane context (lane.c), and ./build.sh
// check-call-graph checks the rest (call_graph.c).
#define BUSTER_UNIT_DRIVER 0
#define BUSTER_UNIT_X86 1
#define BUSTER_UNIT_ASSEMBLER 2
#define BUSTER_UNIT_LINK 3
#define BUSTER_UNIT_EXECUTABLE 4
#define BUSTER_UNIT_DYNAMIC 5
#ifndef BUSTER_UNIT
#define BUSTER_UNIT BUSTER_UNIT_DRIVER
#endif
#define BUSTER_IN_UNIT(unit) (BUSTER_UNIT == (unit))

// An entry point in a unit that isn't its module's home: an inline definition, which clang emits only to inline it,
// and noinline keeps it from that, so that the unit's calls go to the home's external definition. Calling the module's
// static functions from it is a C2y feature that clang takes in C17 as an extension (-Wstatic-in-inline): the
// definition is only ever compiled in its home.
#define BUSTER_ELSEWHERE inline __attribute__((noinline))
#pragma clang diagnostic ignored "-Wstatic-in-inline"
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
#define BUSTER_HOME_DRIVER
#else
#define BUSTER_HOME_DRIVER BUSTER_ELSEWHERE
#endif
#if BUSTER_IN_UNIT(BUSTER_UNIT_DYNAMIC)
#define BUSTER_HOME_DYNAMIC
#else
#define BUSTER_HOME_DYNAMIC BUSTER_ELSEWHERE
#endif
// The linker's home (link.c's, the import's, the runtime's and the executable writer's entry points).
#define BUSTER_LINKER_ENTRY BUSTER_HOME_DYNAMIC

// The ISA requirement tables are immutable and need no initialization. Share their x86 unit's copy without sharing
// encoder storage or adding calls/loads to the local table-building kernels. Standalone inclusions stay static.
#if BUSTER_IN_UNIT(BUSTER_UNIT_X86)
#define BUSTER_X86_TARGET_DATA __attribute__((visibility("hidden")))
#else
#define BUSTER_X86_TARGET_DATA_ELSEWHERE
#endif

#include <stdint.h>
#include <inttypes.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>
#include <assert.h>
#include <errno.h>

#define BUSTER_ARRAY_LENGTH(x) (sizeof(x) / sizeof((x)[0]))
#define BUSTER_COMPILE_TIME_STRING_LENGTH(strlit) (BUSTER_ARRAY_LENGTH(strlit) - 1)
#define BUSTER_S8_INIT(strlit) {.pointer = (char*)(strlit), .length = BUSTER_COMPILE_TIME_STRING_LENGTH(strlit)}
#define BUSTER_S8(strlit) ((String8)BUSTER_S8_INIT(strlit))

// The compiler driver the tests run as their reference: clang, which also builds this compiler, rather than the system's
// cc, which GNU/Linux usually makes GCC. A test that would spell "cc" names this instead.
#define BUSTER_TEST_CC "clang"

// OS-dependent includes
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>

// CPU architecture dependent includes
#include "host_isa.h"

#include "buster/compiler/string8.h"

// The tests' normalized temporary directory, for the test files and benchmarks that build their trees from it.
#include "buster/compiler/test_paths.h"

// The external tools the cross-checks spawn, probed once per command (#1129), and their tests, for the test-tool command.
// Every test file after this point sees its types and functions.
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) || BUSTER_IN_UNIT(BUSTER_UNIT_X86) || BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
#include "buster/compiler/test_tool.c"
#endif

// The x86-64 encoder and its tests, for the test-x86-encoder command. Its benchmark is another translation unit.
#include "buster/compiler/x86_64_encoder.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) || BUSTER_IN_UNIT(BUSTER_UNIT_X86) || BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER) || BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
#include "buster/compiler/x86_64_encoder_test.c"
#endif
#include "buster/compiler/x86_64_disassembler.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_X86)
#include "buster/compiler/x86_64_disassembler_test.c"
#endif
#include "buster/compiler/x86_64_disassembler_cli.c"
int run_x86_disassembler_benchmark(int argc, char** argv);
int run_x86_encoder_benchmark(int argc, char** argv);

// The lane base layer (groups of threads, and the arenas they allocate from) and its tests, for the test-lanes command.
// Its benchmark is another translation unit.
#include "buster/compiler/lane.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) || BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
#include "buster/compiler/lane_test.c"
#endif
int run_lane_benchmark(int argc, char** argv);

// The clang and gcc runs the tests compare with, kept between runs (#542), and its tests, for the test-oracle-cache
// command.
#include "buster/compiler/oracle_cache.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
#include "buster/compiler/oracle_cache_test.c"
#endif
#include "buster/compiler/x86_target_forms.c"

// The link representation (atoms, symbols, fixups and names, which the object writer and the linker share), the test
// programs generated in it, and their tests, for the test-link command.
#include "buster/compiler/link.c"
#include "buster/compiler/link_program.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK) || BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
#include "buster/compiler/link_test.c"
#endif
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK) || BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
#include "buster/compiler/link_order_test.c"
#endif

// The object writer (ET_REL objects from the link representation) and its tests, for the test-object-writer command.
// Its benchmark is another translation unit.
#include "buster/compiler/object_writer.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_X86) || BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER) || BUSTER_IN_UNIT(BUSTER_UNIT_LINK) || BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
#include "buster/compiler/object_writer_test.c"
#endif
#include "buster/compiler/debug.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
#include "buster/compiler/debug_test.c"
#endif
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
#include "buster/compiler/debug_benchmark.c"
#endif
int run_object_writer_benchmark(int argc, char** argv);

// The import path's readers (ELF objects, archives, shared libraries and linker scripts into the link representation),
// the C runtime's files, found and imported with them, and their tests, for the test-import command.
#include "buster/compiler/import.c"
#include "buster/compiler/runtime.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
#include "buster/compiler/import_test.c"
#endif
int run_import_benchmark(int argc, char** argv);

// The executables (layout, patching, the build ID and the output file) and their tests, for the test-executable
// command. Its benchmark is another translation unit.
#include "buster/compiler/executable.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK) || BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE) || BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER)
#include "buster/compiler/executable_test.c"
#endif
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
#include "buster/compiler/debug_executable_test.c"
#endif
// The object writer's DWARF checks (ObjectOptions.debug), which test-object-writer runs: they need debug.c's units and
// the executable tests' ELF reading.
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
#include "buster/compiler/object_debug_test.c"
#endif
int run_executable_benchmark(int argc, char** argv);

// A dynamic executable's or shared library's file read back, for the tests of the linkers.
#if BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
#include "buster/compiler/dynamic_image_test.c"
#endif

// Foreign inputs (other compilers' objects, archives, shared libraries and scripts: opened, parsed and resolved, with
// the archive members the link needs loaded and COMDAT groups picked) and their tests, for the test-foreign command. Its
// benchmark is another translation unit.
#include "buster/compiler/inflate.c"
#include "buster/compiler/zstd_decompress.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
#include "buster/compiler/inflate_test.c"
#include "buster/compiler/zstd_decompress_test.c"
#endif
#include "buster/compiler/foreign.c"
#include "buster/compiler/foreign_unwind.c"
#include "buster/compiler/foreign_gc.c"
#include "buster/compiler/foreign_link.c"
#include "buster/compiler/foreign_relink.c"
#include "buster/compiler/foreign_gc_link.c"
#include "buster/compiler/foreign_unwind_dedup.c"
#include "buster/compiler/foreign_unwind_dedup_link.c"
#include "buster/compiler/foreign_strings.c"
#include "buster/compiler/foreign_strings_link.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
#include "buster/compiler/foreign_driver.c"
#include "buster/compiler/foreign_test.c"
#endif
int run_foreign_benchmark(int argc, char** argv);
// The link benchmark (the direct path against the object writer and the linkers, on the same programs) and the floors'
// (what the machine and the kernel charge a linker) are other translation units.
int run_link_benchmark(int argc, char** argv);
int run_floors_benchmark(int argc, char** argv);
int run_floors_input_tests(void);

// Branch sizing (each branch's rel8 or rel32 form inside a function, before it's encoded), the functions its tests
// generate, and its tests, for the test-branch-sizing command. Its benchmark is another translation unit.
#include "buster/compiler/branch_sizing.c"
#include "buster/compiler/branch_sizing_generate.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) || BUSTER_IN_UNIT(BUSTER_UNIT_X86)
#include "buster/compiler/branch_sizing_test.c"
#endif
int run_branch_sizing_benchmark(int argc, char** argv);

// What the x86 forms a code generator emits mean (their effects, the immediate's contract, the operand-resolved effects
// and the value-preserving form choice), before the assembler's matcher, which takes its values' immediates from it.
// Its tests, for the test-x86-semantics command, follow the assembler's (they take the encoder's tests' printer and
// branch sizing's tests' runner, and check x86_match.c against the shared rule). Its benchmark is another translation
// unit.
#include "buster/compiler/x86_semantics.c"

#include "buster/compiler/x86_match.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_X86)
#include "buster/compiler/x86_target_test.c"
#endif
#include "buster/compiler/assembler.c"
#include "buster/compiler/assembler_driver.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER)
#include "buster/compiler/assembler_test.c"
#endif
#if BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER)
#include "buster/compiler/assembler_benchmark.c"
#endif
// bake-tables (#590): the encoder's, the x86 semantics' and the disassembler's tables written into this executable's
// own file, built, by build.sh, from this unit, whose copies assemble uses (baked.h).
#if BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER)
#include "buster/compiler/baked.c"
#endif

#include "buster/compiler/x86_semantics_test.c"
int run_x86_semantics_benchmark(int argc, char** argv);

// The call graph check (the style's rule against recursion, on the compiler's own LLVM IR) and its tests, for the
// check-call-graph and test-call-graph commands.
#include "buster/compiler/call_graph.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
#include "buster/compiler/call_graph_test.c"
#endif

// The profiling tools (ab, and the reports of perf's and objdump's text: hot-loops, label-spills, spill-report and
// branch-misses) and their tests, for the test-profile command.
#include "buster/compiler/profile.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
#include "buster/compiler/profile_test.c"
#endif

// The runner the 9700X job runs its tests through (a list of commands at once, each one's output printed in the list's
// order) and its tests, for the parallel and test-parallel commands.
#include "buster/compiler/parallel.c"
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
#include "buster/compiler/parallel_test.c"
#endif

// The other units' main_command, each in its own unit (at the top).
int main_unit_x86(int argc, char** argv, bool* found);
int main_unit_assembler(int argc, char** argv, bool* found);
int main_unit_link(int argc, char** argv, bool* found);
int main_unit_executable(int argc, char** argv, bool* found);
int main_unit_dynamic(int argc, char** argv, bool* found);
int main_foreign_link_command(int count, char** arguments);

#if !BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
// The foreign fixtures supply this shared helper's callers. Keep its semantic reference in the other units without
// parsing the fixtures or emitting code; the executable unit still checks the real callers with unused warnings on.
static __attribute__((unused)) void main_foreign_test_interfaces(void)
{
    (void)&foreign_unwind_dedup_section_offset;
}
#endif

#if !BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
static __attribute__((unused)) void main_driver_test_interfaces(void)
{
    (void)&oracle_cache_report;
    (void)&oracle_test_run;
    (void)&oracle_cache_disable;
    (void)&oracle_epoch_begin;
    (void)&oracle_epoch_end;
    (void)&oracle_epoch_file;
}
#endif

static __attribute__((unused)) void main_x86_test_interfaces(void)
{
    (void)&branch_sizing_generate;
    (void)&branch_sizing_chain;
}

#if !BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER)
// The assembler's tests supply the record path's callers (its round trip and its own tests): the assembler's unit
// checks them with unused warnings on.
static __attribute__((unused)) void main_assembler_test_interfaces(void)
{
    (void)&asm_assemble_code;
}
#endif

#if !BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
static __attribute__((unused)) void main_link_test_interfaces(void)
{
    (void)&debug_write;
    (void)&debug_finalize;
}
#endif

#if BUSTER_IN_UNIT(BUSTER_UNIT_X86)
// The x86 unit reads the object writer's tests for their ELF views; the link unit checks the file reader's callers.
static __attribute__((unused)) void main_object_test_interfaces(void)
{
    (void)&object_test_read_file;
}
#endif

// Runs the command argv[1] names if it is one of this unit's (*found). Each branch first tests the unit whose code it
// is, so that the other units' branches fold to false (at the top). noinline keeps this function's frame, the tests'
// locals, out of main's.
static __attribute__((noinline)) int main_command(int argc, char** argv, bool* found)
{
    int result = 0;
    *found = true;
    // The chain's head: a command line without a command is no unit's.
    if (argc < 2)
    {
        *found = false;
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER) && argc >= 2 && strcmp(argv[1], "assemble") == 0)
    {
        result = run_assembler_command(argc - 2, argv + 2);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "test-x86-semantics") == 0)
    {
        result = run_x86_semantics_tests(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-x86-semantics") == 0)
    {
        result = run_x86_semantics_benchmark(argc - 1, argv + 1);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER) && argc >= 2 && strcmp(argv[1], "test-assembler") == 0)
    {
        result = run_assembler_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER) && argc >= 2 && strcmp(argv[1], "benchmark-assembler") == 0)
    {
        result = run_assembler_benchmark(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER) && argc >= 2 && strcmp(argv[1], "bake-tables") == 0)
    {
        result = run_bake_command(argc - 1, argv + 1);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_ASSEMBLER) && argc >= 2 && strcmp(argv[1], "test-baked-tables") == 0)
    {
        result = run_baked_tables_test(argc - 1, argv + 1);
    }
#endif
#if BUSTER_IN_UNIT(BUSTER_UNIT_X86)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_X86) && argc >= 2 && strcmp(argv[1], "test-x86-encoder") == 0)
    {
        result = run_x86_encoder_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_X86) && argc >= 2 && strcmp(argv[1], "test-x86-target") == 0)
    {
        result = run_x86_target_tests();
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-x86-encoder") == 0)
    {
        result = run_x86_encoder_benchmark(argc - 1, argv + 1);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_X86)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_X86) && argc >= 2 && strcmp(argv[1], "test-x86-disassembler") == 0)
    {
        result = run_x86_disassembler_tests(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "disassemble") == 0)
    {
        result = run_x86_disassembler(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-x86-disassembler") == 0)
    {
        result = run_x86_disassembler_benchmark(argc - 1, argv + 1);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "test-lanes") == 0)
    {
        result = run_lane_tests(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-lanes") == 0)
    {
        result = run_lane_benchmark(argc - 1, argv + 1);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_LINK) && argc >= 2 && strcmp(argv[1], "test-link") == 0)
    {
        result = run_link_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_LINK) && argc >= 2 && strcmp(argv[1], "test-object-writer") == 0)
    {
        result = run_object_writer_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_LINK) && argc >= 2 && strcmp(argv[1], "test-debug") == 0)
    {
        result = run_debug_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_LINK) && argc >= 2 && strcmp(argv[1], "benchmark-debug") == 0)
    {
        result = run_debug_benchmark(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-object-writer") == 0)
    {
        result = run_object_writer_benchmark(argc - 1, argv + 1);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_LINK)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_LINK) && argc >= 2 && strcmp(argv[1], "test-import") == 0)
    {
        result = run_import_tests(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-import") == 0)
    {
        result = run_import_benchmark(argc - 1, argv + 1);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE) && argc >= 2 && strcmp(argv[1], "test-executable") == 0)
    {
        result = run_executable_tests(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-executable") == 0)
    {
        result = run_executable_benchmark(argc - 1, argv + 1);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE) && argc >= 2 && strcmp(argv[1], "test-inflate") == 0)
    {
        result = run_inflate_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE) && argc >= 2 && strcmp(argv[1], "test-zstd") == 0)
    {
        result = run_zstd_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE) && argc >= 2 && strcmp(argv[1], "test-foreign") == 0)
    {
        result = run_foreign_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE) && argc >= 2 && strcmp(argv[1], "test-foreign-corpus") == 0)
    {
        result = run_foreign_corpus_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_EXECUTABLE) && argc >= 2 && strcmp(argv[1], "benchmark-foreign-strings") == 0)
    {
        result = run_foreign_strings_benchmark(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-foreign") == 0)
    {
        result = run_foreign_benchmark(argc - 1, argv + 1);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-link") == 0)
    {
        result = run_link_benchmark(argc - 1, argv + 1);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-floors") == 0)
    {
        result = run_floors_benchmark(argc - 1, argv + 1);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc == 2 && strcmp(argv[1], "test-floors-input") == 0)
    {
        result = run_floors_input_tests();
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_X86)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_X86) && argc >= 2 && strcmp(argv[1], "test-branch-sizing") == 0)
    {
        result = run_branch_sizing_tests(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "benchmark-branch-sizing") == 0)
    {
        result = run_branch_sizing_benchmark(argc - 1, argv + 1);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "check-call-graph") == 0)
    {
        result = run_check_call_graph(argc - 2, argv + 2);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "test-call-graph") == 0)
    {
        result = run_call_graph_tests(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 &&
             (strcmp(argv[1], "ab") == 0 || strcmp(argv[1], "hot-loops") == 0 || strcmp(argv[1], "label-spills") == 0 ||
              strcmp(argv[1], "spill-report") == 0 || strcmp(argv[1], "branch-misses") == 0 || strcmp(argv[1], "time-runs") == 0 ||
              strcmp(argv[1], "start-order") == 0 || strcmp(argv[1], "start-trace") == 0))
    {
        result = run_profile_command(argc - 1, argv + 1);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "test-profile") == 0)
    {
        result = run_profile_tests(argc - 2, argv + 2);
    }
#endif
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "parallel") == 0)
    {
        result = run_parallel_command(argc - 1, argv + 1);
    }
#if BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER)
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "test-parallel") == 0)
    {
        result = run_parallel_tests(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "test-tool") == 0)
    {
        result = test_tool_command(argc - 2, argv + 2);
    }
    else if (BUSTER_IN_UNIT(BUSTER_UNIT_DRIVER) && argc >= 2 && strcmp(argv[1], "test-oracle-cache") == 0)
    {
        result = run_oracle_cache_tests(argc - 2, argv + 2);
    }
#endif
    else
    {
        *found = false;
    }
    return result;
}

#if BUSTER_UNIT == BUSTER_UNIT_DRIVER
#if BUSTER_FUZZ_AVAILABLE
#include BUSTER_FUZZ_ENTRY
extern int LLVMFuzzerRunDriver(int* argc, char*** argv, int (*callback)(const uint8_t*, size_t));
// Weak: present whenever LeakSanitizer is linked (the fuzz builds' combined `address` mode), null otherwise.
extern int __lsan_do_recoverable_leak_check(void) __attribute__((weak));
#endif

// The baked tables' pages made writable (#2886): the bake makes the segment that holds them read-only (baked.c's
// bake_seal). A test, a benchmark or a tool may build them again, or put their state back to unbuilt, so every command
// but a link's starts so: one mprotect, which a file the bake didn't seal (or a link without the section) has nothing
// to change for.
extern char __start_buster_baked[] __attribute__((weak));
extern char __stop_buster_baked[] __attribute__((weak));

static void main_baked_writable(void)
{
    const uintptr_t first = (uintptr_t)__start_buster_baked & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1);
    const uintptr_t last = ((uintptr_t)__stop_buster_baked + BUSTER_ARENA_PAGE_BYTES - 1) & ~(uintptr_t)(BUSTER_ARENA_PAGE_BYTES - 1);
    if (first != 0 && last > first)
    {
        mprotect((void*)first, last - first, PROT_READ | PROT_WRITE);
    }
}

// What a command line that names no command gets.
// The usage: on standard output and status 0 when `--help` asks for it (the hosted product's install runs it to see that
// the executable starts on its runner), else on standard error and status 1.
static int main_usage(bool asked)
{
    fputs("usage: compiler COMMAND [ARGUMENT]...\n"
          "  assemble, disassemble, link-foreign, bake-tables, parallel, check-call-graph,\n"
          "  test-* and benchmark-* (docs/commands/README.md lists them)\n",
          asked ? stdout : stderr);
    return asked ? 0 : 1;
}

static int main_driver(int argc, char** argv)
{
    // A link's .bss in base pages (arena_static_base_pages) before the process touches any of it (#1444): with
    // transparent huge pages `always`, a read of a 2 MB stretch of .bss maps the huge zero page, and a write to it, even
    // after the advice, then takes a huge page of its own. A test or benchmark keeps its .bss as the kernel gives it.
    const bool links = argc >= 2 && strcmp(argv[1], "link-foreign") == 0;
    if (links)
    {
        arena_static_base_pages();
    }
    else
    {
        main_baked_writable();
    }
    // Base pages on a virtual machine, or as BUSTER_HUGE_PAGES says (#1109), before any arena is reserved; and a link's
    // of other compilers' objects unadvised (#4273), whose advised arenas' faults compacted the 9700X's memory for 18% of
    // a debug link's samples on one lane and 24% on eight.
    arena_page_policy(getenv("BUSTER_HUGE_PAGES"), links);
#if BUSTER_SANITIZER_RESOURCES
    const char* no_threads = getenv("BUSTER_TEST_NO_LANE_THREADS");
    lane_test_resources.no_threads = no_threads != 0 && strcmp(no_threads, "1") == 0;
#endif
    // A test's hook, in every build (#905): the session's lane of this index fails to start (LaneProcess.fail_at),
    // written only when it is set.
    const char* fail_at = getenv("BUSTER_TEST_LANE_FAIL_AT");
    if (fail_at != 0)
    {
        lane_process.fail_at = (uint32_t)strtoul(fail_at, 0, 10);
    }
    bool found = false;
    int result = 0;
    if (links)
    {
        arena_limits_fix();
        result = main_foreign_link_command(argc - 2, argv + 2);
        lane_exit_helper_start();
        found = true;
    }
    if (!found)
    {
        result = main_unit_x86(argc, argv, &found);
    }
    if (!found)
    {
        result = main_unit_assembler(argc, argv, &found);
    }
    if (!found)
    {
        result = main_unit_link(argc, argv, &found);
    }
    if (!found)
    {
        result = main_unit_executable(argc, argv, &found);
    }
    if (!found)
    {
        result = main_unit_dynamic(argc, argv, &found);
    }
    if (!found)
    {
        result = main_command(argc, argv, &found);
    }
    if (!found)
    {
        result = main_usage(argc == 2 && strcmp(argv[1], "--help") == 0);
    }
    return result;
}

#if defined(BUSTER_HOST_STATIC) && BUSTER_HOST_STATIC
// A static executable's start without registering its .eh_frame with libgcc's unwinder (#652). Where the unwinder is
// linked, which glibc's pthread_exit and pthread_cancel bring, crtbeginT.o's frame_dummy registers it, and libgcc 13
// and later then sorts its every FDE: 1.16 million of the 1.41 million instructions of an empty file's -fsyntax-only, and
// its 634 KB read at every start. The link wraps both functions (cmake/BusterSettings.cmake) into these, which do
// nothing: libgcc finds the frames through glibc's _dl_find_object without the registration, as a dynamic executable's
// crtbegin.o leaves it to, and test-lanes checks that backtrace walks them.
void __wrap___register_frame_info(const void* begin, void* object);
void* __wrap___deregister_frame_info(const void* begin);

void __wrap___register_frame_info(const void* begin, void* object)
{
    (void)begin;
    (void)object;
}

void* __wrap___deregister_frame_info(const void* begin)
{
    (void)begin;
    return 0;
}
#endif

int main(int argc, char** argv)
{
    int result;
#if defined(RLIMIT_STACK)
    // Lane 0 runs on this thread (lane.c), and its tests take more than an 8 MB soft limit leaves under the
    // sanitizers: raise the soft limit toward 32 MB where the hard one allows. Best effort: the lanes' own threads
    // carry their stacks already (BUSTER_LANE_STACK_BYTES).
    {
        struct rlimit stack;
        if (getrlimit(RLIMIT_STACK, &stack) == 0 && stack.rlim_cur != RLIM_INFINITY &&
            stack.rlim_cur < (rlim_t)32 * 1024 * 1024)
        {
            stack.rlim_cur = stack.rlim_max == RLIM_INFINITY || stack.rlim_max >= (rlim_t)32 * 1024 * 1024 ? (rlim_t)32 * 1024 * 1024 : stack.rlim_max;
            (void)setrlimit(RLIMIT_STACK, &stack);
        }
    }
#endif
#if BUSTER_FUZZ_AVAILABLE
    // The no-main engine takes over before normal command dispatch. Keep its
    // signal handlers, argument parsing, crash artifacts and replay protocol.
    if (argc >= 2 && strcmp(argv[1], "--fuzz") == 0)
    {
        // LeakSanitizer probes ptrace once per process, before its first leak scan, by forking a child and waiting
        // for it; LLVM 23.1.4's wait neither retries EINTR nor checks its result. libFuzzer's -timeout arms a
        // repeating SIGALRM without SA_RESTART, so an alarm during that wait reads an uninitialized status as a
        // child killed by a signal and reports "ptrace appears to be blocked" (#2060). Scanning once here, before
        // the engine arms its timer, runs that probe with no timer to interrupt it. A leak it finds is still
        // reported and still fails the hosted audit.
        if (__lsan_do_recoverable_leak_check)
        {
            __lsan_do_recoverable_leak_check();
        }
        argv[1] = argv[0];
        argc -= 1;
        argv += 1;
        result = LLVMFuzzerRunDriver(&argc, &argv, buster_fuzz_test_input);
    }
    else
#endif
    {
        result = main_driver(argc, argv);
    }
    return result;
}
#elif BUSTER_UNIT == BUSTER_UNIT_X86
int main_unit_x86(int argc, char** argv, bool* found)
{
    return main_command(argc, argv, found);
}
#elif BUSTER_UNIT == BUSTER_UNIT_ASSEMBLER
int main_unit_assembler(int argc, char** argv, bool* found)
{
    return main_command(argc, argv, found);
}
#elif BUSTER_UNIT == BUSTER_UNIT_LINK
int main_unit_link(int argc, char** argv, bool* found)
{
    return main_command(argc, argv, found);
}
#elif BUSTER_UNIT == BUSTER_UNIT_EXECUTABLE
int main_unit_executable(int argc, char** argv, bool* found)
{
    return main_command(argc, argv, found);
}

int main_foreign_link_command(int count, char** arguments)
{
    return run_foreign_link(count, arguments);
}
#elif BUSTER_UNIT == BUSTER_UNIT_DYNAMIC
int main_unit_dynamic(int argc, char** argv, bool* found)
{
    return main_command(argc, argv, found);
}
#endif
