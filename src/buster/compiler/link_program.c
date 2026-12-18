// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The test programs: whole programs for the tests and benchmarks of the linker (link.c, import.c, foreign*.c and
// executable.c). link_program_generate makes one from LinkProgramOptions, deterministic from the seed and sized by the
// options, so that a benchmark can scale it up. It prints each translation unit as GNU assembly (AT&T syntax, with
// function and data sections and CFI directives, as a compiler's -S output has them), assembles each with clang -c into
// a directory of its own, and imports the objects into the link representation (import_object), binding each unit's
// references to the symbols another unit defines (link_program_bind). A test that needs the files reads them from
// LinkProgram.directory (link_program_object_path); one that needs the representation has LinkProgram.link. #5396
// replaced the encoder and the object writer that made the code's bytes and the objects before.
//
// A program is one of two kinds, as LinkProgramOptions.libc says:
//   - Without libc, a static executable whose _start makes system calls, as with -nostdlib. Its objects link with
//     ld -static -e _start, at any fixed address, below 2 GB with LinkProgramOptions.absolute. The linker provides
//     __init_array_start, __init_array_end, __fini_array_start and __fini_array_end (BUSTER_LINK_SOURCE_LINKER), and the
//     program headers in a loaded segment, where the auxiliary vector's AT_PHDR points.
//   - With libc, a main that the C runtime calls: its objects link with cc, which makes a PIE unless given -no-pie, so
//     without absolute. The runtime sets up TLS, and runs the init functions before main and the fini functions after
//     it. The program imports write, strlen, environ and __errno_location from libc (BUSTER_LINK_SOURCE_RUNTIME_SHARED,
//     without a type, as undefined symbols are in a compiler's objects), and its code reaches them through the GOT.
//   - With LinkProgramOptions.shared, a program that calls libc built as a shared library, as -shared links it: its
//     main is buster_library_main, which a program loads the library (dlopen) to call (dlsym) with main's arguments,
//     after the loader has run its init functions. Its code is position-independent: its functions (the workers,
//     buster_mix and buster_library_main) are its exports, global with default visibility, which another object may
//     preempt, and every other global symbol is hidden, since the code reaches the variables and buster_constants
//     RIP-relatively (PC32, PC64) and takes their sizes; its thread-locals are reached with initial-exec (GOTTPOFF),
//     since a shared library can't know their offsets from the thread pointer (local-exec's TPOFF32).
// Either kind refers through the GOT to buster_absent, a weak symbol that nothing defines (BUSTER_LINK_SOURCE_NONE).
// Link either with wild 0.10, which doesn't link SIZE32 and SIZE64, without LinkProgramOptions.sizes. The program
// prints a checksum of everything it read, as 16 hexadecimal digits and a newline (LinkProgram.output), and exits with
// status 0; what a link gets wrong changes the checksum or crashes the program. Each unit is a translation unit, one
// object:
//   - _start (GLOBAL, unit 0, without libc) calls buster_main with the initial stack. buster_main finds the program
//     headers through the auxiliary vector, sets up the TLS block from PT_TLS in buster_tls_area (variant II: the
//     block ends at the thread pointer, aligned to p_align, which points at itself, and its start keeps p_vaddr's
//     remainder modulo p_align, which isn't 0 when a linker starts .tdata off .tbss's larger alignment) and sets FS
//     with arch_prctl, calls the entries from __init_array_start to __init_array_end, calls every worker through
//     buster_functions with depth 1 and folds each result into the checksum with buster_mix, calls the entries from
//     __fini_array_start to __fini_array_end, folds the values that buster_globals and buster_far point at and the
//     values that link_program_emit_kinds and link_program_emit_imports read, writes the checksum with
//     buster_write_hex and exits with exit_group.
//   - main (GLOBAL, unit 0, with libc) does the same from the workers on, but for the fini functions, and returns 0.
//     Before the workers, it stores a value from the plan in errno, a thread-local of libc's (through
//     __errno_location), and link_program_emit_imports reads it back after them: if the program's TLS block overlapped
//     libc's, the workers' stores would change it. buster_write_hex writes with libc's write.
//   - Workers f_N (GLOBAL, unit N % units): each reads a global RIP-relatively (PC32) and one through the GOT
//     (LOAD_GOT), an entry of buster_constants (PC32 with an addend), a thread-local with local-exec (TPOFF32) and one
//     with initial-exec (GOTTPOFF), and a byte of a string in its unit's pool (PC32); mixes them with filler
//     arithmetic; stores the result to a global (PC32) and adds it to the local-exec thread-local (TPOFF32); and with
//     depth 1 calls another worker directly (CALL), one through the GOT (CALL_GOT) and buster_mix (CALL), each with
//     depth 0.
//   - Globals g_N and thread-locals t_N (unit N % units): 8 bytes, or 16 aligned to 16 (an over-aligned object), with
//     random initial values (DATA, TDATA) or zero (BSS, TBSS): the first of each has a value and the second is zero.
//     The first of each is GLOBAL, and of the others, a quarter are LOCAL, which only their own unit refers to. Each is
//     in a section of its own, as -fdata-sections puts them.
//   - init_N and fini_N (LOCAL, unit N % units) add a constant to a global; their unit's .init_array or .fini_array
//     lists them (ABS64).
//   - A string pool per unit (.rodata.str1.1, STRINGS), whose strings the code reaches through local labels. Unit 0's
//     starts with the hexadecimal digits.
//   - In unit 0 besides: buster_mix (GLOBAL), buster_write_hex, buster_constants (RODATA, GLOBAL), buster_functions
//     and buster_globals (DATA_RELRO, ABS64; buster_globals' last entries point into buster_constants, with addends),
//     buster_relative (DATA_RELRO, PC64), buster_far (DATA, ABS64 with addends past 2^32, which go to the side table
//     and which the code subtracts again), buster_output (BSS), and buster_tls_area (BSS) without libc or
//     buster_imports (DATA_RELRO, ABS64 to strlen) with it.
//   - Unwind tables: each function's CFI follows its pushes and pops as a compiler's does, so that each unit's
//     .eh_frame (EH_FRAME) has clang's CIE and an FDE for each of the unit's functions.
// Every class but NONE, INIT and FINI (which only the C runtime's objects have) appears given two thread-locals, an
// init function and a fini function (as with the defaults), and every fixup kind: ABS32, ABS32S and ABS64 in code only
// with absolute addresses, and SIZE32 and SIZE64 only with sizes. With libc, a fini function shows only if it crashes,
// since it runs after the output is written.
// LinkProgram.output comes from a model of the program that link_program_generate runs: the same arithmetic in C, on
// the same random choices.
//
// Entry points: link_program_default_options, link_program_generate, link_program_object_path and
// link_program_release. main.c includes this file after link.c, import.c and test_process.c, whose runner assembles
// the units. Layout, in this order: the API (LinkProgramOptions, LinkProgram and the prototypes); the plan, which holds
// the random choices (LinkProgramPlan and link_program_plan); the model (link_program_mix, link_program_model_body and
// link_program_run_model); the code (LinkProgramCode, LinkProgramBuilder, the instruction builders, the printer,
// link_program_finish, and link_program_emit_start, _mix, _write_hex, _hooks, _fold, _kinds, _imports, _runtime, _main,
// _worker and _hook); the data (link_program_emit_variable and link_program_emit_data); the symbols
// (link_program_add_symbols); and generating (link_program_emit_unit, link_program_assemble, link_program_import,
// link_program_bind and link_program_generate).

#include "buster/compiler/test_paths.h"
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <stdlib.h>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>

extern char** environ;

// ---------------------------------------------------------------------------------------------------------------------
// API

// 16 hexadecimal digits and a newline.
#define BUSTER_LINK_PROGRAM_OUTPUT_BYTES 17
// Each count in the options is at most this, which keeps every id and every table's length well within 32 bits, and the
// code within the 2 GB that PC32 fields reach.
#define BUSTER_LINK_PROGRAM_MAX_COUNT (1u << 22)
#define BUSTER_LINK_PROGRAM_MAX_FILLER 64
// The directory a program's files are in: TMPDIR's buster-program-XXXXXX; and a path of link_program_write_link's.
#define BUSTER_LINK_PROGRAM_DIRECTORY_BYTES 512
#define BUSTER_LINK_PROGRAM_PATH_BYTES 4096

typedef struct LinkProgramOptions LinkProgramOptions;
struct LinkProgramOptions
{
    uint64_t seed;
    // Each at least 1, and at most BUSTER_LINK_PROGRAM_MAX_COUNT.
    uint32_t units;
    uint32_t functions;
    uint32_t globals;
    uint32_t thread_locals;
    // Strings per unit, each of 1 to BUSTER_LINK_PROGRAM_MAX_STRING bytes; at least 1.
    uint32_t strings;
    // At most BUSTER_LINK_PROGRAM_MAX_COUNT each; 0 is allowed.
    uint32_t init_functions;
    uint32_t fini_functions;
    // A worker has from 0 to this many filler instructions, at most BUSTER_LINK_PROGRAM_MAX_FILLER.
    uint32_t filler;
    // Whether the code has absolute addresses (ABS32, ABS32S, and ABS64 in a movabs), which only an executable at a
    // fixed address below 2 GB can have: not a PIE.
    bool absolute;
    // Whether the code takes symbols' sizes (SIZE32 and SIZE64), which wild 0.10 doesn't link.
    bool sizes;
    // Whether the program calls libc: a main that the C runtime calls, and imports from libc, instead of a _start that
    // makes system calls.
    bool libc;
    // Whether the program is a shared library (-shared), which a program loads (dlopen) to call its entry,
    // buster_library_main, with main's arguments: position-independent code, whose exports are its functions alone (see
    // the orientation comment). With libc, and without absolute.
    bool shared;
    // Whether each function goes in a section of its own (.text.NAME, as -ffunction-sections puts them; one atom each),
    // or each unit's functions in one .text (one atom a unit).
    bool function_sections;
    // Whether link_program_release leaves the directory and its files.
    bool keep;
    // Whether link_program_generate stops at the units' objects, without importing them into LinkProgram.link (whose
    // entry and code_bytes stay 0): for a caller that reads the files alone.
    bool files_only;
};

typedef struct LinkProgramPlan LinkProgramPlan;
typedef struct LinkProgramBuilder LinkProgramBuilder;

typedef struct LinkProgram LinkProgram;
struct LinkProgram
{
    Link link;
    // What the link's tables, its names' bytes and the objects' bytes (which the link's atoms point into) are in,
    // which link_program_release releases.
    Arena tables;
    Arena names;
    Arena bytes;
    // The plan, the builder and the code being built, and the import's scratch.
    Arena work;
    LinkProgramPlan* plan;
    // What it was generated with.
    LinkProgramOptions options;
    // The directory with each unit's assembly (unit_N.s), object (unit_N.o) and clang's messages (unit_N.log).
    char directory[BUSTER_LINK_PROGRAM_DIRECTORY_BYTES];
    // _start, or main with libc (buster_library_main for a shared library).
    SymbolId entry;
    // What the program writes to its standard output.
    uint8_t output[BUSTER_LINK_PROGRAM_OUTPUT_BYTES];
    // How many instructions its functions have, and their bytes of code (the TEXT atoms').
    uint64_t instructions;
    uint64_t code_bytes;
    // Why link_program_generate failed, or 0.
    const char* problem;
};

// Small sizes, for the tests.
static __attribute__((unused)) LinkProgramOptions link_program_default_options(void);
// Generates the program the options describe: its files in a new directory, and its link in `program`, whose arenas it
// reserves. Returns false, with program->problem (and program->link.error if the representation refused a record), if
// the options are out of range, a file can't be written, clang fails or memory runs out; release the program either
// way.
static __attribute__((unused)) bool link_program_generate(LinkProgram* program, LinkProgramOptions options);
// The path of unit `unit`'s file with `extension` ("s", "o"), in `buffer`: false if it doesn't fit.
static __attribute__((unused)) bool link_program_object_path(const LinkProgram* program, uint32_t unit, const char* extension, char* buffer, uint64_t capacity);
// Copies unit `unit`'s object to `destination`: whether every byte was written.
static __attribute__((unused)) bool link_program_copy_object(const LinkProgram* program, uint32_t unit, const char* destination);
// Unit `unit`'s object's bytes, read into `arena`, or empty if it can't be read.
static __attribute__((unused)) String8 link_program_read_unit(const LinkProgram* program, uint32_t unit, Arena* arena);
// Releases the program's memory and, unless LinkProgramOptions.keep, removes its directory.
static __attribute__((unused)) void link_program_release(LinkProgram* program);

// ---------------------------------------------------------------------------------------------------------------------
// The plan: every random choice, which the code and the model both follow.

#define BUSTER_LINK_PROGRAM_MAX_STRING 24
#define BUSTER_LINK_PROGRAM_CONSTANTS 16
// buster_globals' entries into buster_constants, and buster_far's entries.
#define BUSTER_LINK_PROGRAM_CONSTANT_POINTERS 4
#define BUSTER_LINK_PROGRAM_FAR_POINTERS 4
// buster_far's entry j points at its global plus (j + 1) << BUSTER_LINK_PROGRAM_FAR_SHIFT.
#define BUSTER_LINK_PROGRAM_FAR_SHIFT 32
// The globals that link_program_emit_kinds reads, one for each of GOTPCREL, PC64, SIZE32, SIZE64, ABS32, ABS32S and
// ABS64 (in code).
#define BUSTER_LINK_PROGRAM_KIND_GLOBALS 7
// buster_mix's multiplier (MurmurHash2's), an imm32 that fits sign-extended.
#define BUSTER_LINK_PROGRAM_MIX_MULTIPLIER 0x5bd1e995
// How many times a variable is picked at random before the pick falls back to the first one, which is global.
#define BUSTER_LINK_PROGRAM_PICKS 4
// Functions start on 16 bytes, padded with int3 (0xcc), as lld pads them.
#define BUSTER_LINK_PROGRAM_FUNCTION_ALIGNMENT_LOG2 4
#define BUSTER_LINK_PROGRAM_INT3 0xcc
// What the thread pointer has above it in buster_tls_area: its own address, in the first 8 bytes.
#define BUSTER_LINK_PROGRAM_TCB_BYTES 64
// splitmix64's increment.
#define BUSTER_LINK_PROGRAM_GOLDEN_RATIO 0x9E3779B97F4A7C15ull

// The filler instructions' operations on the accumulator: add and xor with an imm32, rotate left by an imm8 and
// multiply by an imm32.
typedef enum LinkProgramOperation
{
    LINK_PROGRAM_ADD,
    LINK_PROGRAM_XOR,
    LINK_PROGRAM_ROTATE,
    LINK_PROGRAM_MULTIPLY,
    LINK_PROGRAM_OPERATIONS,
} LinkProgramOperation;

typedef struct LinkProgramFiller LinkProgramFiller;
struct LinkProgramFiller
{
    int32_t operand;
    uint8_t operation;
};

// A worker's choices: what it reads, writes and calls (indices of globals, thread-locals, strings and workers).
typedef struct LinkProgramWorker LinkProgramWorker;
struct LinkProgramWorker
{
    int32_t multiplier;
    uint32_t read_global;
    uint32_t got_global;
    uint32_t constant;
    uint32_t local_exec;
    uint32_t initial_exec;
    uint32_t string;
    // The byte of the string it reads, and the byte's value.
    uint32_t string_byte;
    uint8_t string_value;
    uint32_t write_global;
    uint32_t callee;
    uint32_t got_callee;
    // Its filler instructions in LinkProgramPlan.fillers.
    uint32_t filler_begin;
    uint32_t filler_count;
};

// A global or a thread-local. The first of each has a value and is global, and the second is zero, so that DATA and
// BSS, and with two thread-locals TDATA and TBSS, all have atoms.
typedef struct LinkProgramVariable LinkProgramVariable;
struct LinkProgramVariable
{
    uint64_t value;
    bool local;
    uint8_t alignment_log2;
};

// An init or fini function: the global it adds to, and what it adds.
typedef struct LinkProgramHook LinkProgramHook;
struct LinkProgramHook
{
    uint32_t global;
    int32_t addend;
};

struct LinkProgramPlan
{
    LinkProgramOptions options;
    LinkProgramWorker* workers;
    LinkProgramFiller* fillers;
    LinkProgramVariable* globals;
    LinkProgramVariable* thread_locals;
    // The init functions, then the fini functions.
    LinkProgramHook* hooks;
    uint64_t constants[BUSTER_LINK_PROGRAM_CONSTANTS];
    uint32_t constant_pointers[BUSTER_LINK_PROGRAM_CONSTANT_POINTERS];
    uint32_t far_globals[BUSTER_LINK_PROGRAM_FAR_POINTERS];
    // The globals buster_main reads through the kinds the workers and the tables don't have (link_program_emit_kinds).
    uint32_t kind_globals[BUSTER_LINK_PROGRAM_KIND_GLOBALS];
    // What main stores in errno with libc, and reads back after the workers (link_program_emit_imports).
    int32_t errno_value;
    // Strings: string 0 is the hexadecimal digits, in unit 0, and then each unit has options.strings, unit u's from
    // 1 + u * options.strings. Each string's offset in its unit's pool and its length without the NUL.
    uint32_t string_count;
    uint32_t* string_offsets;
    uint8_t* string_lengths;
    // Each unit's pool, and its length.
    uint8_t** pools;
    uint32_t* pool_lengths;
    // How many globals are global: buster_globals' entries before its constant pointers.
    uint32_t global_globals;
    // buster_tls_area's size: room for every thread-local, the alignment and the thread control block.
    uint32_t tls_area_bytes;
};

// splitmix64's finalizer.
static uint64_t link_program_scramble(uint64_t x)
{
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// splitmix64, whose sequence for a seed starts from the scrambled seed: starting from the seed times the increment
// would make seed s + 1's sequence seed s's without its first number.
static uint64_t link_program_random(uint64_t* state)
{
    *state += BUSTER_LINK_PROGRAM_GOLDEN_RATIO;
    return link_program_scramble(*state);
}

// A number from 0 to bound - 1.
static uint32_t link_program_below(uint64_t* state, uint32_t bound)
{
    return (uint32_t)(((link_program_random(state) >> 32) * bound) >> 32);
}

// A variable that code of `unit` can refer to: any global one or, unless global_only, a local one of the same unit;
// the first variable, which is global, when the random picks keep missing.
static uint32_t link_program_pick(uint64_t* state, const LinkProgramVariable* variables, uint32_t count, uint32_t units, uint32_t unit, bool global_only)
{
    uint32_t result = 0;
    bool found = false;
    for (uint32_t i = 0; !found && i < BUSTER_LINK_PROGRAM_PICKS; i += 1)
    {
        const uint32_t candidate = link_program_below(state, count);
        found = !variables[candidate].local || (!global_only && candidate % units == unit);
        result = found ? candidate : 0;
    }
    return result;
}

static void link_program_plan_variables(uint64_t* state, LinkProgramVariable* variables, uint32_t count)
{
    for (uint32_t i = 0; i < count; i += 1)
    {
        // The first has a value that isn't 0 and the second is zero; a third of the others are zero.
        const uint32_t kind = link_program_below(state, 24);
        const bool zero = i == 1 || (i > 1 && kind < 8);
        const uint64_t value = link_program_random(state) | (i == 0 ? 1 : 0);
        variables[i] = (LinkProgramVariable){
            .value = zero ? 0 : value,
            .local = i != 0 && link_program_below(state, 4) == 0,
            .alignment_log2 = kind % 8 == 7 ? 4 : 3,
        };
    }
}

// Makes every random choice, in a fixed order, so that the seed decides them all. Its arrays are in `arena`.
static bool link_program_plan(LinkProgramPlan* plan, Arena* arena, LinkProgramOptions options)
{
    static const uint8_t hexadecimal_digits[] = "0123456789abcdef";
    const uint32_t units = options.units;
    const uint32_t hooks = options.init_functions + options.fini_functions;
    uint64_t state = link_program_scramble(options.seed);
    *plan = (LinkProgramPlan){
        .options = options,
        .string_count = 1 + units * options.strings,
    };
    plan->workers = BUSTER_ARENA_PUSH_ARRAY(arena, LinkProgramWorker, options.functions);
    plan->fillers = BUSTER_ARENA_PUSH_ARRAY(arena, LinkProgramFiller, (uint64_t)options.functions * options.filler + 1);
    plan->globals = BUSTER_ARENA_PUSH_ARRAY(arena, LinkProgramVariable, options.globals);
    plan->thread_locals = BUSTER_ARENA_PUSH_ARRAY(arena, LinkProgramVariable, options.thread_locals);
    plan->hooks = BUSTER_ARENA_PUSH_ARRAY(arena, LinkProgramHook, hooks + 1);
    plan->string_offsets = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, plan->string_count);
    plan->string_lengths = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, plan->string_count);
    plan->pools = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t*, units);
    plan->pool_lengths = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, units);
    bool result = plan->workers != 0 && plan->fillers != 0 && plan->globals != 0 && plan->thread_locals != 0 && plan->hooks != 0 && plan->string_offsets != 0 &&
                  plan->string_lengths != 0 && plan->pools != 0 && plan->pool_lengths != 0;

    // Strings and pools, unit by unit.
    for (uint32_t unit = 0; result && unit < units; unit += 1)
    {
        const uint32_t first = 1 + unit * options.strings;
        const uint32_t extra = unit == 0 ? (uint32_t)sizeof(hexadecimal_digits) : 0;
        uint8_t* pool = arena_push(arena, (uint64_t)options.strings * (BUSTER_LINK_PROGRAM_MAX_STRING + 1) + extra, 1);
        uint32_t length = 0;
        result = pool != 0;
        if (result && unit == 0)
        {
            memcpy(pool, hexadecimal_digits, sizeof(hexadecimal_digits));
            plan->string_offsets[0] = 0;
            plan->string_lengths[0] = sizeof(hexadecimal_digits) - 1;
            length = sizeof(hexadecimal_digits);
        }
        for (uint32_t i = 0; result && i < options.strings; i += 1)
        {
            const uint32_t string_length = 1 + link_program_below(&state, BUSTER_LINK_PROGRAM_MAX_STRING);
            plan->string_offsets[first + i] = length;
            plan->string_lengths[first + i] = (uint8_t)string_length;
            for (uint32_t j = 0; j < string_length; j += 1)
            {
                pool[length + j] = (uint8_t)('a' + link_program_below(&state, 26));
            }
            pool[length + string_length] = 0;
            length += string_length + 1;
        }
        if (result)
        {
            plan->pools[unit] = pool;
            plan->pool_lengths[unit] = length;
        }
    }

    if (result)
    {
        link_program_plan_variables(&state, plan->globals, options.globals);
        link_program_plan_variables(&state, plan->thread_locals, options.thread_locals);
        // Each thread-local's size, and as much again for the padding a linker may put before it.
        uint64_t tls_bytes = 0;
        for (uint32_t i = 0; i < options.thread_locals; i += 1)
        {
            tls_bytes += 2ull << plan->thread_locals[i].alignment_log2;
        }
        for (uint32_t i = 0; i < options.globals; i += 1)
        {
            plan->global_globals += plan->globals[i].local ? 0 : 1;
        }
        // The block, the padding before it when the thread pointer is aligned down, and the control block.
        plan->tls_area_bytes = (uint32_t)((tls_bytes + 2 * 16 + BUSTER_LINK_PROGRAM_TCB_BYTES + 63) & ~63ull);
        for (uint32_t i = 0; i < BUSTER_LINK_PROGRAM_CONSTANTS; i += 1)
        {
            plan->constants[i] = link_program_random(&state);
        }
        for (uint32_t i = 0; i < BUSTER_LINK_PROGRAM_CONSTANT_POINTERS; i += 1)
        {
            plan->constant_pointers[i] = link_program_below(&state, BUSTER_LINK_PROGRAM_CONSTANTS);
        }
        for (uint32_t i = 0; i < BUSTER_LINK_PROGRAM_FAR_POINTERS; i += 1)
        {
            plan->far_globals[i] = link_program_pick(&state, plan->globals, options.globals, units, 0, true);
        }
        for (uint32_t i = 0; i < BUSTER_LINK_PROGRAM_KIND_GLOBALS; i += 1)
        {
            plan->kind_globals[i] = link_program_pick(&state, plan->globals, options.globals, units, 0, true);
        }
        plan->errno_value = (int32_t)link_program_random(&state);
        for (uint32_t i = 0; i < hooks; i += 1)
        {
            const uint32_t unit = (i < options.init_functions ? i : i - options.init_functions) % units;
            plan->hooks[i] = (LinkProgramHook){
                .global = link_program_pick(&state, plan->globals, options.globals, units, unit, false),
                .addend = (int32_t)link_program_random(&state),
            };
        }
        uint32_t fillers = 0;
        for (uint32_t i = 0; i < options.functions; i += 1)
        {
            const uint32_t unit = i % units;
            const uint32_t string = 1 + unit * options.strings + link_program_below(&state, options.strings);
            const uint32_t string_byte = link_program_below(&state, plan->string_lengths[string]);
            LinkProgramWorker* worker = &plan->workers[i];
            *worker = (LinkProgramWorker){
                .multiplier = (int32_t)link_program_random(&state),
                .read_global = link_program_pick(&state, plan->globals, options.globals, units, unit, false),
                .got_global = link_program_pick(&state, plan->globals, options.globals, units, unit, true),
                .constant = link_program_below(&state, BUSTER_LINK_PROGRAM_CONSTANTS),
                .local_exec = link_program_pick(&state, plan->thread_locals, options.thread_locals, units, unit, false),
                .initial_exec = link_program_pick(&state, plan->thread_locals, options.thread_locals, units, unit, true),
                .string = string,
                .string_byte = string_byte,
                .string_value = plan->pools[unit][plan->string_offsets[string] + string_byte],
                .write_global = link_program_pick(&state, plan->globals, options.globals, units, unit, false),
                .callee = link_program_below(&state, options.functions),
                .got_callee = link_program_below(&state, options.functions),
                .filler_begin = fillers,
                .filler_count = link_program_below(&state, options.filler + 1),
            };
            for (uint32_t j = 0; j < worker->filler_count; j += 1)
            {
                const uint8_t operation = (uint8_t)link_program_below(&state, LINK_PROGRAM_OPERATIONS);
                const int32_t random = (int32_t)link_program_random(&state);
                plan->fillers[fillers + j] = (LinkProgramFiller){
                    .operand = operation == LINK_PROGRAM_ROTATE ? 1 + (random & 0x3f) % 63 : random,
                    .operation = operation,
                };
            }
            fillers += worker->filler_count;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The model: the program's arithmetic in C, from which LinkProgram.output comes.

static uint64_t link_program_mix(uint64_t x)
{
    uint64_t result = (x >> 29) ^ x;
    result *= (uint64_t)(int64_t)BUSTER_LINK_PROGRAM_MIX_MULTIPLIER;
    result ^= result >> 32;
    return result;
}

static uint64_t link_program_rotate(uint64_t x, uint32_t count)
{
    return (x << count) | (x >> (64 - count));
}

// What the worker does before it calls anything, on the globals and thread-locals: the result it returns at depth 0.
static uint64_t link_program_model_body(const LinkProgramPlan* plan, uint64_t* globals, uint64_t* thread_locals, uint32_t index, uint64_t x)
{
    const LinkProgramWorker* worker = &plan->workers[index];
    uint64_t result = x * (uint64_t)(int64_t)worker->multiplier;
    result += globals[worker->read_global];
    result ^= globals[worker->got_global];
    result += plan->constants[worker->constant];
    result += thread_locals[worker->local_exec];
    result += thread_locals[worker->initial_exec];
    result += worker->string_value;
    for (uint32_t i = 0; i < worker->filler_count; i += 1)
    {
        const LinkProgramFiller* filler = &plan->fillers[worker->filler_begin + i];
        const uint64_t operand = (uint64_t)(int64_t)filler->operand;
        if (filler->operation == LINK_PROGRAM_ADD)
        {
            result += operand;
        }
        else if (filler->operation == LINK_PROGRAM_XOR)
        {
            result ^= operand;
        }
        else if (filler->operation == LINK_PROGRAM_ROTATE)
        {
            result = link_program_rotate(result, (uint32_t)filler->operand);
        }
        else
        {
            result *= operand;
        }
    }
    globals[worker->write_global] = result;
    thread_locals[worker->local_exec] += result;
    return result;
}

// Runs the program on the model and writes its output. The globals' and thread-locals' values are in `arena`.
static bool link_program_run_model(const LinkProgramPlan* plan, Arena* arena, uint8_t* output)
{
    static const char digits[] = "0123456789abcdef";
    const LinkProgramOptions* options = &plan->options;
    uint64_t* globals = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, options->globals);
    uint64_t* thread_locals = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, options->thread_locals);
    const bool result = globals != 0 && thread_locals != 0;
    if (result)
    {
        for (uint32_t i = 0; i < options->globals; i += 1)
        {
            globals[i] = plan->globals[i].value;
        }
        for (uint32_t i = 0; i < options->thread_locals; i += 1)
        {
            thread_locals[i] = plan->thread_locals[i].value;
        }
        for (uint32_t i = 0; i < options->init_functions; i += 1)
        {
            globals[plan->hooks[i].global] += (uint64_t)(int64_t)plan->hooks[i].addend;
        }
        uint64_t checksum = 0;
        for (uint32_t i = 0; i < options->functions; i += 1)
        {
            const LinkProgramWorker* worker = &plan->workers[i];
            uint64_t value = link_program_model_body(plan, globals, thread_locals, i, i);
            value += link_program_model_body(plan, globals, thread_locals, worker->callee, value);
            value ^= link_program_model_body(plan, globals, thread_locals, worker->got_callee, value);
            value += link_program_mix(value);
            checksum = link_program_mix(value + checksum);
        }
        // With libc, the fini functions run after main has returned.
        for (uint32_t i = 0; !options->libc && i < options->fini_functions; i += 1)
        {
            const LinkProgramHook* hook = &plan->hooks[options->init_functions + i];
            globals[hook->global] += (uint64_t)(int64_t)hook->addend;
        }
        for (uint32_t i = 0; i < options->globals; i += 1)
        {
            if (!plan->globals[i].local)
            {
                checksum = link_program_mix(globals[i] ^ checksum);
            }
        }
        for (uint32_t i = 0; i < BUSTER_LINK_PROGRAM_CONSTANT_POINTERS; i += 1)
        {
            checksum = link_program_mix(plan->constants[plan->constant_pointers[i]] ^ checksum);
        }
        for (uint32_t i = 0; i < BUSTER_LINK_PROGRAM_FAR_POINTERS; i += 1)
        {
            checksum = link_program_mix(globals[plan->far_globals[i]] ^ checksum);
        }
        // GOTPCREL and PC64 read a global, SIZE32 and SIZE64 take one's size, and ABS32, ABS32S and ABS64 read one.
        const uint32_t* kind = plan->kind_globals;
        checksum = link_program_mix(globals[kind[0]] ^ checksum);
        checksum = link_program_mix(globals[kind[1]] ^ checksum);
        for (uint32_t i = 2; options->sizes && i < 4; i += 1)
        {
            checksum = link_program_mix((1ull << plan->globals[kind[i]].alignment_log2) ^ checksum);
        }
        for (uint32_t i = 4; options->absolute && i < BUSTER_LINK_PROGRAM_KIND_GLOBALS; i += 1)
        {
            checksum = link_program_mix(globals[kind[i]] ^ checksum);
        }
        // The weak reference's slot holds 0. With libc, environ less envp is 0, strlen of the hexadecimal digits is 16,
        // strlen's GOT slot less buster_imports' entry is 0, and errno is what main stored.
        checksum = link_program_mix(checksum);
        if (options->libc)
        {
            checksum = link_program_mix(checksum);
            checksum = link_program_mix(plan->string_lengths[0] ^ checksum);
            checksum = link_program_mix(checksum);
            checksum = link_program_mix((uint32_t)plan->errno_value ^ checksum);
        }
        for (uint32_t i = 0; i < 16; i += 1)
        {
            output[i] = (uint8_t)digits[(checksum >> (60 - 4 * i)) & 15];
        }
        output[16] = '\n';
    }
    return result;
}
// ---------------------------------------------------------------------------------------------------------------------
// The code

// The most instructions a function of the program has (buster_main's 130 or so, or a worker's 37 and its filler), and
// the most branches and labels: branches are jumps within the function, to local labels.
#define BUSTER_LINK_PROGRAM_MAX_INSTRUCTIONS (192 + BUSTER_LINK_PROGRAM_MAX_FILLER)
#define BUSTER_LINK_PROGRAM_MAX_BRANCHES 32
// The longest name a symbol of the program has ("buster_library_main", "__fini_array_start", "f_4194303"), with its
// NUL.
#define BUSTER_LINK_PROGRAM_NAME_BYTES 24

// A function being built: its instructions, the references of their symbolic fields, and its branches and labels.
typedef struct LinkProgramCode LinkProgramCode;
struct LinkProgramCode
{
    X86Instruction instructions[BUSTER_LINK_PROGRAM_MAX_INSTRUCTIONS];
    LinkReference references[BUSTER_LINK_PROGRAM_MAX_INSTRUCTIONS];
    // Each branch's instruction and label, and each label's instruction: the one it is before.
    uint32_t branches[BUSTER_LINK_PROGRAM_MAX_BRANCHES];
    uint32_t branch_labels[BUSTER_LINK_PROGRAM_MAX_BRANCHES];
    uint32_t labels[BUSTER_LINK_PROGRAM_MAX_BRANCHES];
    uint32_t instruction_count;
    uint32_t reference_count;
    uint32_t branch_count;
    uint32_t label_count;
    // How many instructions have BUSTER_X86_FORM_FIXUP.
    uint32_t marked;
};

// A symbol of the program, by the id the code refers to it by: its name (empty for a string, which the code reaches
// through a local label), its BUSTER_LINK_SYMBOL_* flags and what defines it (BUSTER_LINK_SOURCE_PROGRAM for the
// program's own symbols, RUNTIME_SHARED for libc's, LINKER for the linker's and NONE for buster_absent).
typedef struct LinkProgramSymbol LinkProgramSymbol;
struct LinkProgramSymbol
{
    char name[BUSTER_LINK_PROGRAM_NAME_BYTES];
    uint8_t flags;
    uint8_t source;
};

// What generating a program works with: the plan, the function being built, the unit's file and the symbols' ids (0
// for those the program's kind doesn't have). The symbols of each kind are added one after another, from the first's
// id.
struct LinkProgramBuilder
{
    LinkProgram* program;
    const LinkProgramPlan* plan;
    LinkProgramCode* code;
    // The unit being printed, and its assembly file.
    uint32_t unit;
    FILE* file;
    // How many functions have been printed: each function's labels are .L<function>_<label>.
    uint32_t functions_printed;
    LinkProgramSymbol* symbols;
    uint32_t symbol_count;
    uint32_t symbol_capacity;
    SymbolId start;
    // buster_main, or main with libc.
    SymbolId main;
    SymbolId mix;
    SymbolId write_hex;
    SymbolId constants;
    SymbolId functions;
    SymbolId globals_table;
    SymbolId far;
    SymbolId relative;
    SymbolId imports;
    SymbolId tls_area;
    SymbolId output;
    SymbolId absent;
    SymbolId init_array_start;
    SymbolId init_array_end;
    SymbolId fini_array_start;
    SymbolId fini_array_end;
    SymbolId libc_write;
    SymbolId libc_strlen;
    SymbolId libc_environ;
    SymbolId libc_errno_location;
    SymbolId first_worker;
    SymbolId first_global;
    SymbolId first_thread_local;
    SymbolId first_hook;
    SymbolId first_string;
};


// Instructions. A register operand with a form's ModRM.reg and ModRM.rm (or +r) roles, an immediate, a memory operand
// at [base + displacement] or [base + index * 2^scale + displacement], and a symbolic memory operand: RIP-relative, or
// absolute with a segment override in the form (local-exec TLS), whose displacement the fixup fills in.
static X86Instruction link_program_registers(uint32_t form, uint8_t reg, uint8_t rm)
{
    X86Instruction result = {
        .reg = reg,
        .rm = rm,
        .mode = BUSTER_X86_REGISTER_DIRECT,
        .form = (uint16_t)form,
    };
    return result;
}

static X86Instruction link_program_immediate(uint32_t form, uint8_t rm, int32_t immediate)
{
    X86Instruction result = {
        .immediate = immediate,
        .rm = rm,
        .mode = BUSTER_X86_REGISTER_DIRECT,
        .form = (uint16_t)form,
    };
    return result;
}

static X86Instruction link_program_memory(uint32_t form, uint8_t reg, uint8_t base, int32_t displacement)
{
    X86Instruction result = {
        .displacement = displacement,
        .reg = reg,
        .rm = base,
        .mode = BUSTER_X86_MEMORY_BASE,
        .form = (uint16_t)form,
    };
    return result;
}

static X86Instruction link_program_indexed(uint32_t form, uint8_t reg, uint8_t base, uint8_t index, uint8_t scale, int32_t displacement)
{
    X86Instruction result = {
        .displacement = displacement,
        .reg = reg,
        .rm = base,
        .index = index,
        .mode = (uint8_t)BUSTER_X86_MEMORY_BASE_INDEX(scale),
        .form = (uint16_t)form,
    };
    return result;
}

static X86Instruction link_program_rip(uint32_t form, uint8_t reg)
{
    X86Instruction result = {
        .reg = reg,
        .mode = BUSTER_X86_MEMORY_RIP,
        .form = (uint16_t)form,
    };
    return result;
}

static X86Instruction link_program_absolute(uint32_t form, uint8_t reg)
{
    X86Instruction result = {
        .reg = reg,
        .mode = BUSTER_X86_MEMORY_ABSOLUTE,
        .form = (uint16_t)form,
    };
    return result;
}

static X86Instruction link_program_bare(uint32_t form)
{
    X86Instruction result = {
        .form = (uint16_t)form,
    };
    return result;
}

static void link_program_begin(LinkProgramCode* code)
{
    code->instruction_count = 0;
    code->reference_count = 0;
    code->branch_count = 0;
    code->label_count = 0;
    code->marked = 0;
}

static void link_program_add(LinkProgramCode* code, X86Instruction instruction)
{
    assert(code->instruction_count < BUSTER_LINK_PROGRAM_MAX_INSTRUCTIONS);
    code->instructions[code->instruction_count] = instruction;
    code->instruction_count += 1;
}

// Adds an instruction whose `field` refers to target + addend: marked, with its reference.
static void link_program_refer(LinkProgramCode* code, X86Instruction instruction, X86FixupField field, uint8_t kind, SymbolId target, int64_t addend)
{
    instruction.form |= BUSTER_X86_FORM_FIXUP;
    code->references[code->reference_count] = (LinkReference){
        .instruction = code->instruction_count,
        .field = (uint8_t)field,
        .kind = kind,
        .target = target,
        .addend = addend,
    };
    code->reference_count += 1;
    code->marked += 1;
    link_program_add(code, instruction);
}

// A label, placed later with link_program_place.
static uint32_t link_program_label(LinkProgramCode* code)
{
    assert(code->label_count < BUSTER_LINK_PROGRAM_MAX_BRANCHES);
    const uint32_t result = code->label_count;
    code->labels[result] = UINT32_MAX;
    code->label_count += 1;
    return result;
}

static void link_program_place(LinkProgramCode* code, uint32_t label)
{
    code->labels[label] = code->instruction_count;
}

// A jump with a rel32 (JMP_REL32 or a Jcc's) to `label`.
static void link_program_jump(LinkProgramCode* code, uint32_t form, uint32_t label)
{
    assert(code->branch_count < BUSTER_LINK_PROGRAM_MAX_BRANCHES);
    code->branches[code->branch_count] = code->instruction_count;
    code->branch_labels[code->branch_count] = label;
    code->branch_count += 1;
    link_program_add(code, link_program_bare(form));
}


// ---------------------------------------------------------------------------------------------------------------------
// The printer: the function being built as GNU assembly, in AT&T syntax, into the unit's file.

// A register's name by its number and size in bytes (1, 4 or 8), without its %.
static const char* link_program_register_name(uint8_t number, uint32_t bytes)
{
    static const char* const names8[16] = { "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15" };
    static const char* const names4[16] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "r8d", "r9d", "r10d", "r11d", "r12d", "r13d", "r14d", "r15d" };
    static const char* const names1[16] = { "al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil", "r8b", "r9b", "r10b", "r11b", "r12b", "r13b", "r14b", "r15b" };
    const uint8_t index = number & 15;
    return bytes == 1 ? names1[index] : bytes == 4 ? names4[index] : names8[index];
}

// A register class's size in bytes.
static uint32_t link_program_class_bytes(uint8_t operand)
{
    const uint8_t class = operand & BUSTER_X86_OPERAND_CLASS;
    return class == BUSTER_X86_CLASS_GPR8 ? 1 : class == BUSTER_X86_CLASS_GPR32 ? 4 : 8;
}

// The symbol `symbol` as the assembly names it: its name, or a string's local label.
static void link_program_print_symbol(const LinkProgramBuilder* builder, SymbolId symbol)
{
    const LinkProgramSymbol* entry = &builder->symbols[symbol];
    if (entry->name[0] != 0)
    {
        fputs(entry->name, builder->file);
    }
    else
    {
        fprintf(builder->file, ".Ls%u", symbol);
    }
}

// A reference's expression: the target, the operator its kind needs, and the addend.
static void link_program_print_reference(const LinkProgramBuilder* builder, const LinkReference* reference)
{
    link_program_print_symbol(builder, reference->target);
    const uint8_t kind = reference->kind;
    const char* suffix = kind == BUSTER_LINK_FIXUP_CALL_GOT || kind == BUSTER_LINK_FIXUP_LOAD_GOT || kind == BUSTER_LINK_FIXUP_GOTPCREL ? "@GOTPCREL"
                         : kind == BUSTER_LINK_FIXUP_GOTTPOFF                                                                           ? "@GOTTPOFF"
                         : kind == BUSTER_LINK_FIXUP_TPOFF32                                                                            ? "@TPOFF"
                         : kind == BUSTER_LINK_FIXUP_SIZE32 || kind == BUSTER_LINK_FIXUP_SIZE64                                         ? "@SIZE"
                                                                                                                                         : "";
    fputs(suffix, builder->file);
    if (reference->addend != 0)
    {
        fprintf(builder->file, "%+lld", (long long)reference->addend);
    }
}

// The reference of instruction `index`'s field `field`, or 0.
static const LinkReference* link_program_reference_of(const LinkProgramCode* code, uint32_t index, uint8_t field)
{
    const LinkReference* result = 0;
    for (uint32_t i = 0; i < code->reference_count; i += 1)
    {
        const LinkReference* reference = &code->references[i];
        result = reference->instruction == index && reference->field == field ? reference : result;
    }
    return result;
}

// The rm operand: a register of the form's class, or memory, with FS's override and the displacement's reference.
static void link_program_print_rm(const LinkProgramBuilder* builder, const X86Instruction* instruction, const X86FormDescription* description,
                                  const LinkReference* displacement)
{
    FILE* file = builder->file;
    const uint8_t mode = instruction->mode;
    if ((mode & BUSTER_X86_MODE_MEMORY) == 0)
    {
        fprintf(file, "%%%s", link_program_register_name(instruction->rm, link_program_class_bytes(description->rm)));
    }
    else
    {
        if ((instruction->form & BUSTER_X86_FORM_NUMBER) >= BUSTER_X86_FORM_FS)
        {
            fputs("%fs:", file);
        }
        if (displacement != 0)
        {
            link_program_print_reference(builder, displacement);
        }
        else if (instruction->displacement != 0 || (mode & (BUSTER_X86_MODE_BASE | BUSTER_X86_MODE_RIP)) == 0)
        {
            fprintf(file, "%d", instruction->displacement);
        }
        if ((mode & BUSTER_X86_MODE_RIP) != 0)
        {
            fputs("(%rip)", file);
        }
        else if ((mode & BUSTER_X86_MODE_INDEX) != 0)
        {
            fprintf(file, "(%%%s,%%%s,%u)", link_program_register_name(instruction->rm, 8), link_program_register_name(instruction->index, 8),
                    1u << (mode & BUSTER_X86_MODE_SCALE));
        }
        else if ((mode & BUSTER_X86_MODE_BASE) != 0)
        {
            fprintf(file, "(%%%s)", link_program_register_name(instruction->rm, 8));
        }
    }
}

// The immediate: its value, or its reference's expression.
static void link_program_print_immediate(const LinkProgramBuilder* builder, const X86Instruction* instruction, const LinkReference* immediate)
{
    fputc('$', builder->file);
    if (immediate != 0)
    {
        link_program_print_reference(builder, immediate);
    }
    else
    {
        fprintf(builder->file, "%d", instruction->immediate);
    }
}

// Instruction `index` of the function being built, on a line of its own, its branch to a label of function `function`.
static bool link_program_print_instruction(const LinkProgramBuilder* builder, uint32_t index, uint32_t function)
{
    const LinkProgramCode* code = builder->code;
    const X86Instruction* instruction = &code->instructions[index];
    const X86FormDescription* description = x86_form_description(instruction->form);
    const LinkReference* displacement = link_program_reference_of(code, index, X86_FIXUP_DISPLACEMENT);
    const LinkReference* immediate = link_program_reference_of(code, index, X86_FIXUP_IMMEDIATE);
    FILE* file = builder->file;
    const uint8_t syntax = description->syntax;
    const uint32_t bytes = description->operand_bytes;
    const char* suffix = syntax == X86_SYNTAX_NONE || syntax == X86_SYNTAX_RELATIVE ? "" : bytes == 1 ? "b" : bytes == 4 ? "l" : "q";
    // call and jmp through memory take a *.
    const uint32_t form = instruction->form & BUSTER_X86_FORM_NUMBER;
    const bool indirect = form == X86_FORM_CALL_RM64 || form == X86_FORM_JMP_RM64;
    bool result = syntax != X86_SYNTAX_VECTOR;
    fprintf(file, "\t%s%s\t", description->mnemonic, suffix);
    if (syntax == X86_SYNTAX_RM)
    {
        fputs(indirect ? "*" : "", file);
        link_program_print_rm(builder, instruction, description, displacement);
    }
    else if (syntax == X86_SYNTAX_RM_REG)
    {
        fprintf(file, "%%%s, ", link_program_register_name(instruction->reg, link_program_class_bytes(description->reg)));
        link_program_print_rm(builder, instruction, description, displacement);
    }
    else if (syntax == X86_SYNTAX_REG_RM)
    {
        link_program_print_rm(builder, instruction, description, displacement);
        fprintf(file, ", %%%s", link_program_register_name(instruction->reg, link_program_class_bytes(description->reg)));
    }
    else if (syntax == X86_SYNTAX_RM_IMM)
    {
        link_program_print_immediate(builder, instruction, immediate);
        fputs(", ", file);
        link_program_print_rm(builder, instruction, description, displacement);
    }
    else if (syntax == X86_SYNTAX_REG_RM_IMM)
    {
        link_program_print_immediate(builder, instruction, immediate);
        fputs(", ", file);
        link_program_print_rm(builder, instruction, description, displacement);
        fprintf(file, ", %%%s", link_program_register_name(instruction->reg, link_program_class_bytes(description->reg)));
    }
    else if (syntax == X86_SYNTAX_RELATIVE && displacement != 0)
    {
        link_program_print_reference(builder, displacement);
    }
    else if (syntax == X86_SYNTAX_RELATIVE)
    {
        uint32_t label = UINT32_MAX;
        for (uint32_t i = 0; i < code->branch_count; i += 1)
        {
            label = code->branches[i] == index ? code->branch_labels[i] : label;
        }
        result = result && label != UINT32_MAX;
        fprintf(file, ".L%u_%u", function, label);
    }
    fputc('\n', file);
    return result;
}

// The CFI after a push or pop: the CFA's offset from rsp changes by 8, and a callee-saved register pushed is saved at
// the new offset, or restored when popped, as GCC's CFI says.
static void link_program_print_cfi(const LinkProgramBuilder* builder, const X86Instruction* instruction, uint32_t* offset)
{
    static const bool callee_saved[16] = {
        [X86_REGISTER_RBX] = true,
        [X86_REGISTER_RBP] = true,
        [X86_REGISTER_R12] = true,
        [X86_REGISTER_R13] = true,
        [X86_REGISTER_R14] = true,
        [X86_REGISTER_R15] = true,
    };
    const uint32_t form = instruction->form & BUSTER_X86_FORM_NUMBER;
    const bool push = form == X86_FORM_PUSH_R64 || form == X86_FORM_PUSH_RM64;
    const bool pop = form == X86_FORM_POP_R64;
    const bool saved = (form == X86_FORM_PUSH_R64 || pop) && callee_saved[instruction->rm & 15];
    if (push || pop)
    {
        *offset = push ? *offset + 8 : *offset - 8;
        fprintf(builder->file, "\t.cfi_def_cfa_offset %u\n", *offset);
    }
    if (saved && push)
    {
        fprintf(builder->file, "\t.cfi_offset %%%s, -%u\n", link_program_register_name(instruction->rm, 8), *offset);
    }
    else if (saved)
    {
        fprintf(builder->file, "\t.cfi_restore %%%s\n", link_program_register_name(instruction->rm, 8));
    }
}

// A symbol's binding, visibility and type directives.
static void link_program_print_attributes(const LinkProgramBuilder* builder, SymbolId symbol, const char* type)
{
    const LinkProgramSymbol* entry = &builder->symbols[symbol];
    const uint8_t binding = entry->flags & BUSTER_LINK_SYMBOL_BINDING;
    if (binding == BUSTER_LINK_SYMBOL_GLOBAL)
    {
        fprintf(builder->file, "\t.globl\t%s\n", entry->name);
    }
    else if (binding == BUSTER_LINK_SYMBOL_WEAK)
    {
        fprintf(builder->file, "\t.weak\t%s\n", entry->name);
    }
    if ((entry->flags & BUSTER_LINK_SYMBOL_VISIBILITY) == BUSTER_LINK_SYMBOL_HIDDEN)
    {
        fprintf(builder->file, "\t.hidden\t%s\n", entry->name);
    }
    fprintf(builder->file, "\t.type\t%s,@%s\n", entry->name, type);
}

// The section a symbol's bytes go in: `base` (.text, .data, .bss, .tdata, .tbss, .rodata, .data.rel.ro), or
// base.NAME of its own with function sections, with its flags and type.
static void link_program_print_section(const LinkProgramBuilder* builder, const char* base, SymbolId symbol, const char* flags, const char* type)
{
    FILE* file = builder->file;
    fprintf(file, "\t.section\t%s", base);
    if (builder->plan->options.function_sections && symbol != 0)
    {
        fprintf(file, ".%s", builder->symbols[symbol].name);
    }
    fprintf(file, ",\"%s\",@%s\n", flags, type);
}

// Prints the function being built, which defines `symbol`, in unit `unit`'s file: its section, its symbol's directives,
// its instructions with their labels and CFI, and its size.
static bool link_program_finish(LinkProgramBuilder* builder, uint32_t unit, SymbolId symbol)
{
    const LinkProgramCode* code = builder->code;
    LinkProgram* program = builder->program;
    FILE* file = builder->file;
    const uint32_t function = builder->functions_printed;
    const char* name = builder->symbols[symbol].name;
    bool result = unit == builder->unit;
    link_program_print_section(builder, ".text", symbol, "ax", "progbits");
    fputs("\t.p2align\t4, 0xcc\n", file);
    link_program_print_attributes(builder, symbol, "function");
    fprintf(file, "%s:\n\t.cfi_startproc\n", name);
    // The outermost function's (_start's) CFI says instead that the return address is undefined, as glibc's _start's
    // does: it has no caller to unwind to, and its `and rsp, -16` leaves the CFA unknown.
    const bool outermost = symbol == builder->start;
    if (outermost)
    {
        fputs("\t.cfi_undefined %rip\n", file);
    }
    uint32_t offset = 8;
    for (uint32_t i = 0; result && i < code->instruction_count; i += 1)
    {
        for (uint32_t label = 0; label < code->label_count; label += 1)
        {
            if (code->labels[label] == i)
            {
                fprintf(file, ".L%u_%u:\n", function, label);
            }
        }
        result = link_program_print_instruction(builder, i, function);
        if (!outermost)
        {
            link_program_print_cfi(builder, &code->instructions[i], &offset);
        }
    }
    for (uint32_t label = 0; label < code->label_count; label += 1)
    {
        if (code->labels[label] == code->instruction_count)
        {
            fprintf(file, ".L%u_%u:\n", function, label);
        }
    }
    fprintf(file, "\t.cfi_endproc\n\t.size\t%s, .-%s\n", name, name);
    builder->functions_printed += 1;
    program->instructions += code->instruction_count;
    if (!result)
    {
        program->problem = "an instruction the printer can't print";
    }
    return result;
}

// _start: the stack pointer, where the kernel put argc, argv, envp and the auxiliary vector, to buster_main, on a
// 16-byte boundary (the ABI's at a call).
static bool link_program_emit_start(LinkProgramBuilder* builder)
{
    LinkProgramCode* code = builder->code;
    link_program_begin(code);
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_RBP, X86_REGISTER_RBP));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RSP));
    link_program_add(code, link_program_immediate(X86_FORM_AND_RM64_IMM8, X86_REGISTER_RSP, -16));
    link_program_refer(code, link_program_bare(X86_FORM_CALL_REL32), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL, builder->main, 0);
    link_program_add(code, link_program_bare(X86_FORM_UD2));
    return link_program_finish(builder, 0, builder->start);
}

// buster_mix(x): (x >> 29 ^ x) * BUSTER_LINK_PROGRAM_MIX_MULTIPLIER, xored with itself shifted right by 32
// (link_program_mix).
static bool link_program_emit_mix(LinkProgramBuilder* builder)
{
    LinkProgramCode* code = builder->code;
    link_program_begin(code);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RDI));
    link_program_add(code, link_program_immediate(X86_FORM_SHR_RM64_IMM8, X86_REGISTER_RAX, 29));
    link_program_add(code, link_program_registers(X86_FORM_XOR_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RDI));
    X86Instruction multiply = link_program_registers(X86_FORM_IMUL_R64_RM64_IMM32, X86_REGISTER_RAX, X86_REGISTER_RAX);
    multiply.immediate = BUSTER_LINK_PROGRAM_MIX_MULTIPLIER;
    link_program_add(code, multiply);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RCX, X86_REGISTER_RAX));
    link_program_add(code, link_program_immediate(X86_FORM_SHR_RM64_IMM8, X86_REGISTER_RCX, 32));
    link_program_add(code, link_program_registers(X86_FORM_XOR_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RCX));
    link_program_add(code, link_program_bare(X86_FORM_RET));
    return link_program_finish(builder, 0, builder->mix);
}

// buster_write_hex(x): x's 16 hexadecimal digits and a newline in buster_output, written to standard output with the
// write system call, or with libc's write through the GOT, after a push that aligns the stack for the call.
static bool link_program_emit_write_hex(LinkProgramBuilder* builder)
{
    LinkProgramCode* code = builder->code;
    link_program_begin(code);
    const uint32_t digit = link_program_label(code);
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_RSI), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->output, 0);
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_RDX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->first_string, 0);
    link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RCX, 16));
    link_program_place(code, digit);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RDI));
    link_program_add(code, link_program_immediate(X86_FORM_SHR_RM64_IMM8, X86_REGISTER_RAX, 60));
    link_program_add(code, link_program_indexed(X86_FORM_MOVZX_R32_RM8, X86_REGISTER_RAX, X86_REGISTER_RDX, X86_REGISTER_RAX, 0, 0));
    link_program_add(code, link_program_memory(X86_FORM_MOV_RM8_R8, X86_REGISTER_RAX, X86_REGISTER_RSI, 0));
    link_program_add(code, link_program_immediate(X86_FORM_SHL_RM64_IMM8, X86_REGISTER_RDI, 4));
    link_program_add(code, link_program_immediate(X86_FORM_ADD_RM64_IMM8, X86_REGISTER_RSI, 1));
    link_program_add(code, link_program_immediate(X86_FORM_SUB_RM32_IMM8, X86_REGISTER_RCX, 1));
    link_program_jump(code, X86_FORM_JNE_REL32, digit);
    X86Instruction newline = link_program_memory(X86_FORM_MOV_RM8_IMM8, 0, X86_REGISTER_RSI, 0);
    newline.immediate = '\n';
    link_program_add(code, newline);
    const bool libc = builder->plan->options.libc;
    if (libc)
    {
        link_program_add(code, link_program_immediate(X86_FORM_PUSH_R64, X86_REGISTER_RAX, 0));
    }
    link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RDI, 1));
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_RSI), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->output, 0);
    link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RDX, BUSTER_LINK_PROGRAM_OUTPUT_BYTES));
    if (libc)
    {
        link_program_refer(code, link_program_rip(X86_FORM_CALL_RM64, 0), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL_GOT, builder->libc_write, 0);
        link_program_add(code, link_program_immediate(X86_FORM_POP_R64, X86_REGISTER_RCX, 0));
    }
    else
    {
        link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RAX, 1));
        link_program_add(code, link_program_bare(X86_FORM_SYSCALL));
    }
    link_program_add(code, link_program_bare(X86_FORM_RET));
    return link_program_finish(builder, 0, builder->write_hex);
}

// Calls each entry from the symbol `begin` to the symbol `end`, 8 bytes apart, with rbx and r12.
static void link_program_emit_hooks(LinkProgramBuilder* builder, SymbolId begin, SymbolId end)
{
    LinkProgramCode* code = builder->code;
    const uint32_t next = link_program_label(code);
    const uint32_t done = link_program_label(code);
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_RBX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, begin, 0);
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_R12), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, end, 0);
    link_program_place(code, next);
    link_program_add(code, link_program_registers(X86_FORM_CMP_R64_RM64, X86_REGISTER_RBX, X86_REGISTER_R12));
    link_program_jump(code, X86_FORM_JAE_REL32, done);
    link_program_add(code, link_program_memory(X86_FORM_CALL_RM64, 0, X86_REGISTER_RBX, 0));
    link_program_add(code, link_program_immediate(X86_FORM_ADD_RM64_IMM8, X86_REGISTER_RBX, 8));
    link_program_jump(code, X86_FORM_JMP_REL32, next);
    link_program_place(code, done);
}

// Folds rdi into the checksum in r13: r13 = buster_mix(rdi ^ r13).
static void link_program_emit_fold_value(LinkProgramBuilder* builder)
{
    LinkProgramCode* code = builder->code;
    link_program_add(code, link_program_registers(X86_FORM_XOR_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_R13));
    link_program_refer(code, link_program_bare(X86_FORM_CALL_REL32), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL, builder->mix, 0);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_R13, X86_REGISTER_RAX));
}

// Folds into the checksum in r13, with buster_mix, the 8-byte values that `count` entries of the table at `table` point
// at, each less (its index + 1) << BUSTER_LINK_PROGRAM_FAR_SHIFT if `far`; with rbx and r12.
static void link_program_emit_fold(LinkProgramBuilder* builder, SymbolId table, uint32_t count, bool far)
{
    LinkProgramCode* code = builder->code;
    const uint32_t next = link_program_label(code);
    const uint32_t done = link_program_label(code);
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_RBX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, table, 0);
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_R12, X86_REGISTER_R12));
    link_program_place(code, next);
    link_program_add(code, link_program_immediate(X86_FORM_CMP_RM64_IMM32, X86_REGISTER_R12, (int32_t)count));
    link_program_jump(code, X86_FORM_JAE_REL32, done);
    link_program_add(code, link_program_indexed(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RBX, X86_REGISTER_R12, 3, 0));
    if (far)
    {
        link_program_add(code, link_program_memory(X86_FORM_LEA_R64_M, X86_REGISTER_RCX, X86_REGISTER_R12, 1));
        link_program_add(code, link_program_immediate(X86_FORM_SHL_RM64_IMM8, X86_REGISTER_RCX, BUSTER_LINK_PROGRAM_FAR_SHIFT));
        link_program_add(code, link_program_registers(X86_FORM_SUB_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RCX));
    }
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX, 0));
    link_program_emit_fold_value(builder);
    link_program_add(code, link_program_immediate(X86_FORM_ADD_RM64_IMM8, X86_REGISTER_R12, 1));
    link_program_jump(code, X86_FORM_JMP_REL32, next);
    link_program_place(code, done);
}

// Folds a value through each kind that the workers and the tables don't have: a global read through its GOT slot
// with push [rip + slot] (GOTPCREL), through buster_relative, which holds the global's address less its own (PC64),
// with sizes two globals' sizes (SIZE32 in an imm32, SIZE64 in a movabs's imm64), and with absolute addresses, globals
// read through their address as an imm32 (ABS32), a disp32 (ABS32S) and a movabs's imm64 (ABS64).
static void link_program_emit_kinds(LinkProgramBuilder* builder)
{
    const LinkProgramPlan* plan = builder->plan;
    LinkProgramCode* code = builder->code;
    const uint32_t* kind = plan->kind_globals;
    const SymbolId first = builder->first_global;
    link_program_refer(code, link_program_rip(X86_FORM_PUSH_RM64, 0), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_GOTPCREL, first + kind[0], 0);
    link_program_add(code, link_program_immediate(X86_FORM_POP_R64, X86_REGISTER_RAX, 0));
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX, 0));
    link_program_emit_fold_value(builder);
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->relative, 0);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX));
    link_program_add(code, link_program_memory(X86_FORM_ADD_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX, 0));
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RDI, 0));
    link_program_emit_fold_value(builder);
    if (plan->options.sizes)
    {
        link_program_refer(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RDI, 0), X86_FIXUP_IMMEDIATE, BUSTER_LINK_FIXUP_SIZE32, first + kind[2], 0);
        link_program_emit_fold_value(builder);
        link_program_refer(code, link_program_immediate(X86_FORM_MOV_R64_IMM64, X86_REGISTER_RDI, 0), X86_FIXUP_IMMEDIATE, BUSTER_LINK_FIXUP_SIZE64, first + kind[3], 0);
        link_program_emit_fold_value(builder);
    }
    if (plan->options.absolute)
    {
        link_program_refer(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RAX, 0), X86_FIXUP_IMMEDIATE, BUSTER_LINK_FIXUP_ABS32, first + kind[4], 0);
        link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX, 0));
        link_program_emit_fold_value(builder);
        link_program_refer(code, link_program_absolute(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_ABS32S, first + kind[5], 0);
        link_program_emit_fold_value(builder);
        link_program_refer(code, link_program_immediate(X86_FORM_MOV_R64_IMM64, X86_REGISTER_RAX, 0), X86_FIXUP_IMMEDIATE, BUSTER_LINK_FIXUP_ABS64, first + kind[6], 0);
        link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX, 0));
        link_program_emit_fold_value(builder);
    }
}

// Folds what the imports give: buster_absent's GOT slot, which holds 0, and with libc, environ (through its GOT slot)
// less main's envp in r14, strlen of the hexadecimal digits called through buster_imports, strlen's GOT slot less
// buster_imports' entry, and errno, which main stored before the workers ran.
static void link_program_emit_imports(LinkProgramBuilder* builder)
{
    LinkProgramCode* code = builder->code;
    link_program_refer(code, link_program_rip(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_LOAD_GOT, builder->absent, 0);
    link_program_emit_fold_value(builder);
    if (builder->plan->options.libc)
    {
        link_program_refer(code, link_program_rip(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_LOAD_GOT, builder->libc_environ, 0);
        link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX, 0));
        link_program_add(code, link_program_registers(X86_FORM_SUB_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_R14));
        link_program_emit_fold_value(builder);
        link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_RDI), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->first_string, 0);
        link_program_refer(code, link_program_rip(X86_FORM_CALL_RM64, 0), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->imports, 0);
        link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX));
        link_program_emit_fold_value(builder);
        link_program_refer(code, link_program_rip(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_LOAD_GOT, builder->libc_strlen, 0);
        link_program_refer(code, link_program_rip(X86_FORM_SUB_R64_RM64, X86_REGISTER_RDI), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->imports, 0);
        link_program_emit_fold_value(builder);
        link_program_refer(code, link_program_rip(X86_FORM_CALL_RM64, 0), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL_GOT, builder->libc_errno_location, 0);
        link_program_add(code, link_program_memory(X86_FORM_MOV_R32_RM32, X86_REGISTER_RDI, X86_REGISTER_RAX, 0));
        link_program_emit_fold_value(builder);
    }
}

// What the C runtime does before main, for buster_main without libc, which gets the initial stack in rdi: the TLS
// block from PT_TLS, set up as the orientation comment says, and the init functions.
static void link_program_emit_runtime(LinkProgramBuilder* builder)
{
    const LinkProgramPlan* plan = builder->plan;
    LinkProgramCode* code = builder->code;
    const uint32_t environment = link_program_label(code);
    const uint32_t auxiliary = link_program_label(code);
    const uint32_t auxiliary_done = link_program_label(code);
    const uint32_t header = link_program_label(code);
    const uint32_t not_phdr = link_program_label(code);
    const uint32_t headers_done = link_program_label(code);
    const uint32_t copy = link_program_label(code);
    const uint32_t copy_done = link_program_label(code);
    const uint32_t tls_done = link_program_label(code);

    // The auxiliary vector is after envp's null, which is after argv's: rdi + 8 * argc + 16 is envp.
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RDI, 0));
    link_program_add(code, link_program_indexed(X86_FORM_LEA_R64_M, X86_REGISTER_RDI, X86_REGISTER_RDI, X86_REGISTER_RAX, 3, 16));
    link_program_place(code, environment);
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RDI, 0));
    link_program_add(code, link_program_immediate(X86_FORM_ADD_RM64_IMM8, X86_REGISTER_RDI, 8));
    link_program_add(code, link_program_registers(X86_FORM_TEST_RM64_R64, X86_REGISTER_RAX, X86_REGISTER_RAX));
    link_program_jump(code, X86_FORM_JNE_REL32, environment);

    // r8, r9 and r10: AT_PHDR, AT_PHNUM and AT_PHENT (56, an Elf64_Phdr, unless it says otherwise).
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_R8, X86_REGISTER_R8));
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_R9, X86_REGISTER_R9));
    link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_R10, 56));
    link_program_place(code, auxiliary);
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RDI, 0));
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RCX, X86_REGISTER_RDI, 8));
    link_program_add(code, link_program_immediate(X86_FORM_ADD_RM64_IMM8, X86_REGISTER_RDI, 16));
    link_program_add(code, link_program_registers(X86_FORM_TEST_RM64_R64, X86_REGISTER_RAX, X86_REGISTER_RAX));
    link_program_jump(code, X86_FORM_JE_REL32, auxiliary_done);
    static const uint8_t entries[] = { 3, 5, 4 };
    static const uint8_t entry_registers[] = { X86_REGISTER_R8, X86_REGISTER_R9, X86_REGISTER_R10 };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(entries); i += 1)
    {
        link_program_add(code, link_program_immediate(X86_FORM_CMP_RM64_IMM8, X86_REGISTER_RAX, entries[i]));
        link_program_add(code, link_program_registers(X86_FORM_CMOVE_R64_RM64, entry_registers[i], X86_REGISTER_RCX));
    }
    link_program_jump(code, X86_FORM_JMP_REL32, auxiliary);
    link_program_place(code, auxiliary_done);

    // The program headers, with rcx the next and rsi how many are left: rdx becomes PT_TLS's, and r11 the load bias
    // (AT_PHDR less PT_PHDR's address, or 0 without PT_PHDR).
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_RDX, X86_REGISTER_RDX));
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_R11, X86_REGISTER_R11));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RCX, X86_REGISTER_R8));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RSI, X86_REGISTER_R9));
    link_program_place(code, header);
    link_program_add(code, link_program_registers(X86_FORM_TEST_RM64_R64, X86_REGISTER_RSI, X86_REGISTER_RSI));
    link_program_jump(code, X86_FORM_JE_REL32, headers_done);
    link_program_add(code, link_program_memory(X86_FORM_MOV_R32_RM32, X86_REGISTER_RAX, X86_REGISTER_RCX, 0));
    link_program_add(code, link_program_immediate(X86_FORM_CMP_RM32_IMM8, X86_REGISTER_RAX, 6));
    link_program_jump(code, X86_FORM_JNE_REL32, not_phdr);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_R11, X86_REGISTER_R8));
    link_program_add(code, link_program_memory(X86_FORM_SUB_R64_RM64, X86_REGISTER_R11, X86_REGISTER_RCX, 16));
    link_program_place(code, not_phdr);
    link_program_add(code, link_program_immediate(X86_FORM_CMP_RM32_IMM8, X86_REGISTER_RAX, 7));
    link_program_add(code, link_program_registers(X86_FORM_CMOVE_R64_RM64, X86_REGISTER_RDX, X86_REGISTER_RCX));
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RCX, X86_REGISTER_R10));
    link_program_add(code, link_program_immediate(X86_FORM_SUB_RM64_IMM8, X86_REGISTER_RSI, 1));
    link_program_jump(code, X86_FORM_JMP_REL32, header);
    link_program_place(code, headers_done);
    link_program_add(code, link_program_registers(X86_FORM_TEST_RM64_R64, X86_REGISTER_RDX, X86_REGISTER_RDX));
    link_program_jump(code, X86_FORM_JE_REL32, tls_done);

    // The TLS block: rcx the alignment (at least 1), r9 the offset of the image's first byte from it (p_vaddr modulo
    // the alignment, which the block's start keeps), rax the block's start's distance below the thread pointer (p_memsz
    // plus that offset, rounded up to the alignment, less the offset, as glibc and the linkers compute it), r8 the
    // thread pointer (the area's end less the control block, aligned down), rdi the block's start; then p_filesz bytes
    // of the image (p_vaddr plus the bias), a byte at a time. The rest of the block is .bss, so already zero.
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RCX, X86_REGISTER_RDX, 48));
    link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RAX, 1));
    link_program_add(code, link_program_registers(X86_FORM_TEST_RM64_R64, X86_REGISTER_RCX, X86_REGISTER_RCX));
    link_program_add(code, link_program_registers(X86_FORM_CMOVE_R64_RM64, X86_REGISTER_RCX, X86_REGISTER_RAX));
    link_program_add(code, link_program_memory(X86_FORM_LEA_R64_M, X86_REGISTER_R10, X86_REGISTER_RCX, -1));
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_R9, X86_REGISTER_RDX, 16));
    link_program_add(code, link_program_registers(X86_FORM_AND_R64_RM64, X86_REGISTER_R9, X86_REGISTER_R10));
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RDX, 40));
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_R9));
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_R10));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RSI, X86_REGISTER_RCX));
    link_program_add(code, link_program_immediate(X86_FORM_NEG_RM64, X86_REGISTER_RSI, 0));
    link_program_add(code, link_program_registers(X86_FORM_AND_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RSI));
    link_program_add(code, link_program_registers(X86_FORM_SUB_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_R9));
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_R8), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->tls_area,
                       plan->tls_area_bytes - BUSTER_LINK_PROGRAM_TCB_BYTES);
    link_program_add(code, link_program_registers(X86_FORM_AND_R64_RM64, X86_REGISTER_R8, X86_REGISTER_RSI));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_R8));
    link_program_add(code, link_program_registers(X86_FORM_SUB_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX));
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RSI, X86_REGISTER_RDX, 16));
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RSI, X86_REGISTER_R11));
    link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64, X86_REGISTER_RCX, X86_REGISTER_RDX, 32));
    link_program_place(code, copy);
    link_program_add(code, link_program_registers(X86_FORM_TEST_RM64_R64, X86_REGISTER_RCX, X86_REGISTER_RCX));
    link_program_jump(code, X86_FORM_JE_REL32, copy_done);
    link_program_add(code, link_program_memory(X86_FORM_MOV_R8_RM8, X86_REGISTER_RAX, X86_REGISTER_RSI, 0));
    link_program_add(code, link_program_memory(X86_FORM_MOV_RM8_R8, X86_REGISTER_RAX, X86_REGISTER_RDI, 0));
    link_program_add(code, link_program_immediate(X86_FORM_ADD_RM64_IMM8, X86_REGISTER_RSI, 1));
    link_program_add(code, link_program_immediate(X86_FORM_ADD_RM64_IMM8, X86_REGISTER_RDI, 1));
    link_program_add(code, link_program_immediate(X86_FORM_SUB_RM64_IMM8, X86_REGISTER_RCX, 1));
    link_program_jump(code, X86_FORM_JMP_REL32, copy);
    link_program_place(code, copy_done);
    // The thread pointer points at itself, and arch_prctl(ARCH_SET_FS, it) makes it FS's base.
    link_program_add(code, link_program_memory(X86_FORM_MOV_RM64_R64, X86_REGISTER_R8, X86_REGISTER_R8, 0));
    link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RDI, 0x1002));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RSI, X86_REGISTER_R8));
    link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RAX, 158));
    link_program_add(code, link_program_bare(X86_FORM_SYSCALL));
    link_program_place(code, tls_done);

    link_program_emit_hooks(builder, builder->init_array_start, builder->init_array_end);
}

// buster_main(stack), or main(argc, argv, envp) with libc: see the orientation comment. Its five pushes align the stack
// for its calls. buster_main never returns, and main returns 0.
static bool link_program_emit_main(LinkProgramBuilder* builder)
{
    const LinkProgramPlan* plan = builder->plan;
    const bool libc = plan->options.libc;
    LinkProgramCode* code = builder->code;
    link_program_begin(code);
    const uint32_t work = link_program_label(code);
    const uint32_t work_done = link_program_label(code);
    static const uint8_t saved[] = { X86_REGISTER_RBX, X86_REGISTER_R12, X86_REGISTER_R13, X86_REGISTER_R14, X86_REGISTER_R15 };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(saved); i += 1)
    {
        link_program_add(code, link_program_immediate(X86_FORM_PUSH_R64, saved[i], 0));
    }
    if (libc)
    {
        // envp in r14, and errno, which link_program_emit_imports reads back.
        link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_R14, X86_REGISTER_RDX));
        link_program_refer(code, link_program_rip(X86_FORM_CALL_RM64, 0), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL_GOT, builder->libc_errno_location, 0);
        X86Instruction store = link_program_memory(X86_FORM_MOV_RM32_IMM32, 0, X86_REGISTER_RAX, 0);
        store.immediate = plan->errno_value;
        link_program_add(code, store);
    }
    else
    {
        link_program_emit_runtime(builder);
    }

    // Every worker f_i(i, 1), through buster_functions: r13 = buster_mix(f_i(i, 1) + r13).
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_R13, X86_REGISTER_R13));
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_RBX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->functions, 0);
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_R12, X86_REGISTER_R12));
    link_program_place(code, work);
    link_program_add(code, link_program_immediate(X86_FORM_CMP_RM64_IMM32, X86_REGISTER_R12, (int32_t)plan->options.functions));
    link_program_jump(code, X86_FORM_JAE_REL32, work_done);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_R12));
    link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RSI, 1));
    link_program_add(code, link_program_indexed(X86_FORM_CALL_RM64, 0, X86_REGISTER_RBX, X86_REGISTER_R12, 3, 0));
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_R13));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RAX));
    link_program_refer(code, link_program_bare(X86_FORM_CALL_REL32), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL, builder->mix, 0);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_R13, X86_REGISTER_RAX));
    link_program_add(code, link_program_immediate(X86_FORM_ADD_RM64_IMM8, X86_REGISTER_R12, 1));
    link_program_jump(code, X86_FORM_JMP_REL32, work);
    link_program_place(code, work_done);

    if (!libc)
    {
        link_program_emit_hooks(builder, builder->fini_array_start, builder->fini_array_end);
    }
    link_program_emit_fold(builder, builder->globals_table, plan->global_globals + BUSTER_LINK_PROGRAM_CONSTANT_POINTERS, false);
    link_program_emit_fold(builder, builder->far, BUSTER_LINK_PROGRAM_FAR_POINTERS, true);
    link_program_emit_kinds(builder);
    link_program_emit_imports(builder);

    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_R13));
    link_program_refer(code, link_program_bare(X86_FORM_CALL_REL32), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL, builder->write_hex, 0);
    if (libc)
    {
        link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_RAX, X86_REGISTER_RAX));
        for (uint32_t i = BUSTER_ARRAY_LENGTH(saved); i != 0; i -= 1)
        {
            link_program_add(code, link_program_immediate(X86_FORM_POP_R64, saved[i - 1], 0));
        }
        link_program_add(code, link_program_bare(X86_FORM_RET));
    }
    else
    {
        // exit_group(0).
        link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_RDI, X86_REGISTER_RDI));
        link_program_add(code, link_program_immediate(X86_FORM_MOV_R32_IMM32, X86_REGISTER_RAX, 231));
        link_program_add(code, link_program_bare(X86_FORM_SYSCALL));
        link_program_add(code, link_program_bare(X86_FORM_UD2));
    }
    return link_program_finish(builder, 0, builder->main);
}

// f_index(x, depth): see the orientation comment and link_program_model_body. rbx holds the result and r12 the depth;
// the three pushes align the stack for the calls.
static bool link_program_emit_worker(LinkProgramBuilder* builder, uint32_t index)
{
    const LinkProgramPlan* plan = builder->plan;
    const LinkProgramWorker* worker = &plan->workers[index];
    LinkProgramCode* code = builder->code;
    link_program_begin(code);
    const uint32_t done = link_program_label(code);
    link_program_add(code, link_program_immediate(X86_FORM_PUSH_R64, X86_REGISTER_RBX, 0));
    link_program_add(code, link_program_immediate(X86_FORM_PUSH_R64, X86_REGISTER_R12, 0));
    link_program_add(code, link_program_immediate(X86_FORM_PUSH_R64, X86_REGISTER_R13, 0));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R32_RM32, X86_REGISTER_R12, X86_REGISTER_RSI));
    X86Instruction multiply = link_program_registers(X86_FORM_IMUL_R64_RM64_IMM32, X86_REGISTER_RBX, X86_REGISTER_RDI);
    multiply.immediate = worker->multiplier;
    link_program_add(code, multiply);
    link_program_refer(code, link_program_rip(X86_FORM_ADD_R64_RM64, X86_REGISTER_RBX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32,
                       builder->first_global + worker->read_global, 0);
    link_program_refer(code, link_program_rip(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_LOAD_GOT,
                       builder->first_global + worker->got_global, 0);
    link_program_add(code, link_program_memory(X86_FORM_XOR_R64_RM64, X86_REGISTER_RBX, X86_REGISTER_RAX, 0));
    link_program_refer(code, link_program_rip(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32, builder->constants,
                       8 * (int64_t)worker->constant);
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RBX, X86_REGISTER_RAX));
    // The local-exec thread-local, which a shared library reaches with initial-exec: its offset from its GOT slot.
    if (plan->options.shared)
    {
        link_program_refer(code, link_program_rip(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_GOTTPOFF,
                           builder->first_thread_local + worker->local_exec, 0);
        link_program_add(code, link_program_memory(X86_FORM_MOV_R64_RM64 + BUSTER_X86_FORM_FS, X86_REGISTER_RAX, X86_REGISTER_RAX, 0));
    }
    else
    {
        link_program_refer(code, link_program_absolute(X86_FORM_MOV_R64_RM64 + BUSTER_X86_FORM_FS, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT,
                           BUSTER_LINK_FIXUP_TPOFF32, builder->first_thread_local + worker->local_exec, 0);
    }
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RBX, X86_REGISTER_RAX));
    link_program_refer(code, link_program_rip(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_GOTTPOFF,
                       builder->first_thread_local + worker->initial_exec, 0);
    link_program_add(code, link_program_memory(X86_FORM_ADD_R64_RM64 + BUSTER_X86_FORM_FS, X86_REGISTER_RBX, X86_REGISTER_RAX, 0));
    link_program_refer(code, link_program_rip(X86_FORM_LEA_R64_M, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32,
                       builder->first_string + worker->string, 0);
    link_program_add(code, link_program_memory(X86_FORM_MOVZX_R32_RM8, X86_REGISTER_RAX, X86_REGISTER_RAX, (int32_t)worker->string_byte));
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RBX, X86_REGISTER_RAX));
    for (uint32_t i = 0; i < worker->filler_count; i += 1)
    {
        const LinkProgramFiller* filler = &plan->fillers[worker->filler_begin + i];
        static const uint16_t forms[LINK_PROGRAM_OPERATIONS] = {
            [LINK_PROGRAM_ADD] = X86_FORM_ADD_RM64_IMM32,
            [LINK_PROGRAM_XOR] = X86_FORM_XOR_RM64_IMM32,
            [LINK_PROGRAM_ROTATE] = X86_FORM_ROL_RM64_IMM8,
            [LINK_PROGRAM_MULTIPLY] = X86_FORM_IMUL_R64_RM64_IMM32,
        };
        X86Instruction instruction = link_program_immediate(forms[filler->operation], X86_REGISTER_RBX, filler->operand);
        instruction.reg = filler->operation == LINK_PROGRAM_MULTIPLY ? X86_REGISTER_RBX : 0;
        link_program_add(code, instruction);
    }
    link_program_refer(code, link_program_rip(X86_FORM_MOV_RM64_R64, X86_REGISTER_RBX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32,
                       builder->first_global + worker->write_global, 0);
    if (plan->options.shared)
    {
        link_program_refer(code, link_program_rip(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_GOTTPOFF,
                           builder->first_thread_local + worker->local_exec, 0);
        link_program_add(code, link_program_memory(X86_FORM_ADD_RM64_R64 + BUSTER_X86_FORM_FS, X86_REGISTER_RBX, X86_REGISTER_RAX, 0));
    }
    else
    {
        link_program_refer(code, link_program_absolute(X86_FORM_ADD_RM64_R64 + BUSTER_X86_FORM_FS, X86_REGISTER_RBX), X86_FIXUP_DISPLACEMENT,
                           BUSTER_LINK_FIXUP_TPOFF32, builder->first_thread_local + worker->local_exec, 0);
    }
    link_program_add(code, link_program_registers(X86_FORM_TEST_RM32_R32, X86_REGISTER_R12, X86_REGISTER_R12));
    link_program_jump(code, X86_FORM_JE_REL32, done);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RBX));
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_RSI, X86_REGISTER_RSI));
    link_program_refer(code, link_program_bare(X86_FORM_CALL_REL32), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL, builder->first_worker + worker->callee, 0);
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RBX, X86_REGISTER_RAX));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RBX));
    link_program_add(code, link_program_registers(X86_FORM_XOR_R32_RM32, X86_REGISTER_RSI, X86_REGISTER_RSI));
    link_program_refer(code, link_program_rip(X86_FORM_CALL_RM64, 0), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL_GOT, builder->first_worker + worker->got_callee,
                       0);
    link_program_add(code, link_program_registers(X86_FORM_XOR_R64_RM64, X86_REGISTER_RBX, X86_REGISTER_RAX));
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RDI, X86_REGISTER_RBX));
    link_program_refer(code, link_program_bare(X86_FORM_CALL_REL32), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_CALL, builder->mix, 0);
    link_program_add(code, link_program_registers(X86_FORM_ADD_R64_RM64, X86_REGISTER_RBX, X86_REGISTER_RAX));
    link_program_place(code, done);
    link_program_add(code, link_program_registers(X86_FORM_MOV_R64_RM64, X86_REGISTER_RAX, X86_REGISTER_RBX));
    link_program_add(code, link_program_immediate(X86_FORM_POP_R64, X86_REGISTER_R13, 0));
    link_program_add(code, link_program_immediate(X86_FORM_POP_R64, X86_REGISTER_R12, 0));
    link_program_add(code, link_program_immediate(X86_FORM_POP_R64, X86_REGISTER_RBX, 0));
    link_program_add(code, link_program_bare(X86_FORM_RET));
    return link_program_finish(builder, index % plan->options.units, builder->first_worker + index);
}

// init_N or fini_N (hook `index` of the plan's): adds its constant to its global.
static bool link_program_emit_hook(LinkProgramBuilder* builder, uint32_t index, uint32_t unit)
{
    const LinkProgramHook* hook = &builder->plan->hooks[index];
    LinkProgramCode* code = builder->code;
    link_program_begin(code);
    link_program_add(code, link_program_immediate(X86_FORM_MOV_RM64_IMM32, X86_REGISTER_RAX, hook->addend));
    link_program_refer(code, link_program_rip(X86_FORM_ADD_RM64_R64, X86_REGISTER_RAX), X86_FIXUP_DISPLACEMENT, BUSTER_LINK_FIXUP_PC32,
                       builder->first_global + hook->global, 0);
    link_program_add(code, link_program_bare(X86_FORM_RET));
    return link_program_finish(builder, unit, builder->first_hook + index);
}

// ---------------------------------------------------------------------------------------------------------------------
// The data

// Starts the bytes of data symbol `symbol` in its section: the section, the alignment, the symbol's directives and its
// label.
static void link_program_begin_object(LinkProgramBuilder* builder, const char* base, const char* flags, const char* type, uint8_t alignment_log2, SymbolId symbol)
{
    link_program_print_section(builder, base, symbol, flags, type);
    fprintf(builder->file, "\t.p2align\t%u\n", alignment_log2);
    link_program_print_attributes(builder, symbol, (builder->symbols[symbol].flags & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_TLS ? "tls_object" : "object");
    fprintf(builder->file, "%s:\n", builder->symbols[symbol].name);
}

// Ends data symbol `symbol`'s bytes, of `size` bytes.
static void link_program_end_object(LinkProgramBuilder* builder, SymbolId symbol, uint64_t size)
{
    fprintf(builder->file, "\t.size\t%s, %llu\n", builder->symbols[symbol].name, (unsigned long long)size);
}

// A table of `count` pointers (ABS64) in `symbol`: entry i points at targets[i] plus addends[i] (or plus 0 without
// addends).
static void link_program_emit_pointers(LinkProgramBuilder* builder, const char* base, SymbolId symbol, const SymbolId* targets, const int64_t* addends, uint32_t count)
{
    link_program_begin_object(builder, base, "aw", "progbits", 3, symbol);
    for (uint32_t i = 0; i < count; i += 1)
    {
        fputs("\t.quad\t", builder->file);
        link_program_print_symbol(builder, targets[i]);
        const int64_t addend = addends != 0 ? addends[i] : 0;
        if (addend != 0)
        {
            fprintf(builder->file, "%+lld", (long long)addend);
        }
        fputc('\n', builder->file);
    }
    link_program_end_object(builder, symbol, 8 * (uint64_t)count);
}

// A global or a thread-local: its value in its first 8 bytes, or zero-fill.
static void link_program_emit_variable(LinkProgramBuilder* builder, const LinkProgramVariable* variable, bool tls, SymbolId symbol)
{
    const uint64_t size = 1ull << variable->alignment_log2;
    const bool zero = variable->value == 0;
    const char* base = zero ? (tls ? ".tbss" : ".bss") : (tls ? ".tdata" : ".data");
    link_program_begin_object(builder, base, tls ? "awT" : "aw", zero ? "nobits" : "progbits", variable->alignment_log2, symbol);
    if (zero)
    {
        fprintf(builder->file, "\t.zero\t%llu\n", (unsigned long long)size);
    }
    else
    {
        fprintf(builder->file, "\t.quad\t%llu\n", (unsigned long long)variable->value);
        if (size > 8)
        {
            fprintf(builder->file, "\t.zero\t%llu\n", (unsigned long long)(size - 8));
        }
    }
    link_program_end_object(builder, symbol, size);
}

// A zero-filled object of `size` bytes in .bss.
static void link_program_emit_zero(LinkProgramBuilder* builder, SymbolId symbol, uint8_t alignment_log2, uint64_t size)
{
    link_program_begin_object(builder, ".bss", "aw", "nobits", alignment_log2, symbol);
    fprintf(builder->file, "\t.zero\t%llu\n", (unsigned long long)size);
    link_program_end_object(builder, symbol, size);
}

// The unit's data: its globals and thread-locals, its string pool, its .init_array and .fini_array, and in unit 0 the
// tables. `targets` and `addends` have room for the longest table.
static void link_program_emit_data(LinkProgramBuilder* builder, SymbolId* targets, int64_t* addends)
{
    const LinkProgramPlan* plan = builder->plan;
    const LinkProgramOptions* options = &plan->options;
    const uint32_t units = options->units;
    const uint32_t unit = builder->unit;
    FILE* file = builder->file;
    for (uint32_t i = unit; i < options->globals; i += units)
    {
        link_program_emit_variable(builder, &plan->globals[i], false, builder->first_global + i);
    }
    for (uint32_t i = unit; i < options->thread_locals; i += units)
    {
        link_program_emit_variable(builder, &plan->thread_locals[i], true, builder->first_thread_local + i);
    }

    // The string pool, each string at its local label.
    fputs("\t.section\t.rodata.str1.1,\"aMS\",@progbits,1\n", file);
    const uint32_t first = unit == 0 ? 0 : 1 + unit * options->strings;
    const uint32_t last = 1 + (unit + 1) * options->strings;
    for (uint32_t string = first; string < last; string += 1)
    {
        fprintf(file, ".Ls%u:\n\t.asciz\t\"%.*s\"\n", builder->first_string + string, (int)plan->string_lengths[string],
                (const char*)plan->pools[unit] + plan->string_offsets[string]);
    }

    // The unit's .init_array and .fini_array, listing its init and fini functions in order.
    for (uint32_t list = 0; list < 2; list += 1)
    {
        const uint32_t hook = list == 0 ? 0 : options->init_functions;
        const uint32_t count = list == 0 ? options->init_functions : options->fini_functions;
        if (unit < count)
        {
            fprintf(file, "\t.section\t%s,\"aw\",@%s\n\t.p2align\t3\n", list == 0 ? ".init_array" : ".fini_array", list == 0 ? "init_array" : "fini_array");
            for (uint32_t i = unit; i < count; i += units)
            {
                fprintf(file, "\t.quad\t%s\n", builder->symbols[builder->first_hook + hook + i].name);
            }
        }
    }

    if (unit == 0)
    {
        link_program_begin_object(builder, ".rodata", "a", "progbits", 4, builder->constants);
        for (uint32_t i = 0; i < BUSTER_LINK_PROGRAM_CONSTANTS; i += 1)
        {
            fprintf(file, "\t.quad\t%llu\n", (unsigned long long)plan->constants[i]);
        }
        link_program_end_object(builder, builder->constants, sizeof(plan->constants));

        for (uint32_t i = 0; i < options->functions; i += 1)
        {
            targets[i] = builder->first_worker + i;
        }
        link_program_emit_pointers(builder, ".data.rel.ro", builder->functions, targets, 0, options->functions);

        uint32_t count = 0;
        for (uint32_t i = 0; i < options->globals; i += 1)
        {
            if (!plan->globals[i].local)
            {
                targets[count] = builder->first_global + i;
                addends[count] = 0;
                count += 1;
            }
        }
        for (uint32_t i = 0; i < BUSTER_LINK_PROGRAM_CONSTANT_POINTERS; i += 1)
        {
            targets[count] = builder->constants;
            addends[count] = 8 * (int64_t)plan->constant_pointers[i];
            count += 1;
        }
        link_program_emit_pointers(builder, ".data.rel.ro", builder->globals_table, targets, addends, count);

        for (uint32_t i = 0; i < BUSTER_LINK_PROGRAM_FAR_POINTERS; i += 1)
        {
            targets[i] = builder->first_global + plan->far_globals[i];
            addends[i] = (int64_t)(i + 1) << BUSTER_LINK_PROGRAM_FAR_SHIFT;
        }
        link_program_emit_pointers(builder, ".data", builder->far, targets, addends, BUSTER_LINK_PROGRAM_FAR_POINTERS);

        // buster_relative: a global's address less its own (PC64).
        link_program_begin_object(builder, ".data.rel.ro", "aw", "progbits", 3, builder->relative);
        fprintf(file, "\t.quad\t%s-.\n", builder->symbols[builder->first_global + plan->kind_globals[1]].name);
        link_program_end_object(builder, builder->relative, 8);

        if (options->libc)
        {
            link_program_emit_pointers(builder, ".data.rel.ro", builder->imports, &builder->libc_strlen, 0, 1);
        }
        else
        {
            link_program_emit_zero(builder, builder->tls_area, 6, plan->tls_area_bytes);
        }
        link_program_emit_zero(builder, builder->output, 3, 24);
    }
}


// ---------------------------------------------------------------------------------------------------------------------
// The symbols

// A symbol, named prefix and number (or prefix alone unless numbered, or nothing without a prefix): its id.
static SymbolId link_program_symbol(LinkProgramBuilder* builder, const char* prefix, uint32_t number, bool numbered, uint8_t flags, uint8_t source)
{
    const SymbolId result = builder->symbol_count;
    assert(result < builder->symbol_capacity);
    LinkProgramSymbol* symbol = &builder->symbols[result];
    *symbol = (LinkProgramSymbol){
        .flags = flags,
        .source = source,
    };
    if (prefix != 0 && numbered)
    {
        snprintf(symbol->name, sizeof(symbol->name), "%s%u", prefix, number);
    }
    else if (prefix != 0)
    {
        snprintf(symbol->name, sizeof(symbol->name), "%s", prefix);
    }
    builder->symbol_count += 1;
    return result;
}

// Adds every symbol, before any code refers to one: the fixed ones, then each kind's in order.
static void link_program_add_symbols(LinkProgramBuilder* builder)
{
    const LinkProgramPlan* plan = builder->plan;
    const LinkProgramOptions* options = &plan->options;
    const uint8_t program = BUSTER_LINK_SOURCE_PROGRAM;
    const uint8_t global_function = BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_FUNCTION;
    const uint8_t local_function = BUSTER_LINK_SYMBOL_LOCAL | BUSTER_LINK_SYMBOL_FUNCTION;
    const uint8_t global_object = BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_OBJECT;
    const uint8_t local_object = BUSTER_LINK_SYMBOL_LOCAL | BUSTER_LINK_SYMBOL_OBJECT;
    const uint8_t linker = BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_NOTYPE | BUSTER_LINK_SYMBOL_HIDDEN;
    // Undefined symbols have no type, as in a compiler's objects.
    const uint8_t import = BUSTER_LINK_SYMBOL_GLOBAL | BUSTER_LINK_SYMBOL_NOTYPE;
    const uint8_t runtime = BUSTER_LINK_SOURCE_RUNTIME_SHARED;
    const bool libc = options->libc;
    // A shared library's data, which its code reaches RIP-relatively, is hidden (see the orientation comment).
    const uint8_t hidden = options->shared ? BUSTER_LINK_SYMBOL_HIDDEN : 0;
    // Id 0 is no symbol.
    builder->symbol_count = 1;
    if (options->shared)
    {
        builder->main = link_program_symbol(builder, "buster_library_main", 0, false, global_function, program);
    }
    else if (libc)
    {
        builder->main = link_program_symbol(builder, "main", 0, false, global_function, program);
    }
    else
    {
        builder->start = link_program_symbol(builder, "_start", 0, false, global_function, program);
        builder->main = link_program_symbol(builder, "buster_main", 0, false, local_function, program);
    }
    builder->mix = link_program_symbol(builder, "buster_mix", 0, false, global_function, program);
    builder->write_hex = link_program_symbol(builder, "buster_write_hex", 0, false, local_function, program);
    builder->constants = link_program_symbol(builder, "buster_constants", 0, false, global_object | hidden, program);
    builder->functions = link_program_symbol(builder, "buster_functions", 0, false, local_object, program);
    builder->globals_table = link_program_symbol(builder, "buster_globals", 0, false, local_object, program);
    builder->far = link_program_symbol(builder, "buster_far", 0, false, local_object, program);
    builder->relative = link_program_symbol(builder, "buster_relative", 0, false, local_object, program);
    builder->output = link_program_symbol(builder, "buster_output", 0, false, local_object, program);
    builder->absent = link_program_symbol(builder, "buster_absent", 0, false, BUSTER_LINK_SYMBOL_WEAK | BUSTER_LINK_SYMBOL_NOTYPE, BUSTER_LINK_SOURCE_NONE);
    if (libc)
    {
        builder->imports = link_program_symbol(builder, "buster_imports", 0, false, local_object, program);
        builder->libc_write = link_program_symbol(builder, "write", 0, false, import, runtime);
        builder->libc_strlen = link_program_symbol(builder, "strlen", 0, false, import, runtime);
        builder->libc_environ = link_program_symbol(builder, "environ", 0, false, import, runtime);
        builder->libc_errno_location = link_program_symbol(builder, "__errno_location", 0, false, import, runtime);
    }
    else
    {
        builder->tls_area = link_program_symbol(builder, "buster_tls_area", 0, false, local_object, program);
        builder->init_array_start = link_program_symbol(builder, "__init_array_start", 0, false, linker, BUSTER_LINK_SOURCE_LINKER);
        builder->init_array_end = link_program_symbol(builder, "__init_array_end", 0, false, linker, BUSTER_LINK_SOURCE_LINKER);
        builder->fini_array_start = link_program_symbol(builder, "__fini_array_start", 0, false, linker, BUSTER_LINK_SOURCE_LINKER);
        builder->fini_array_end = link_program_symbol(builder, "__fini_array_end", 0, false, linker, BUSTER_LINK_SOURCE_LINKER);
    }
    builder->first_worker = builder->symbol_count;
    for (uint32_t i = 0; i < options->functions; i += 1)
    {
        link_program_symbol(builder, "f_", i, true, global_function, program);
    }
    builder->first_global = builder->symbol_count;
    for (uint32_t i = 0; i < options->globals; i += 1)
    {
        link_program_symbol(builder, "g_", i, true, plan->globals[i].local ? local_object : global_object | hidden, program);
    }
    builder->first_thread_local = builder->symbol_count;
    for (uint32_t i = 0; i < options->thread_locals; i += 1)
    {
        const uint8_t binding = plan->thread_locals[i].local ? BUSTER_LINK_SYMBOL_LOCAL : BUSTER_LINK_SYMBOL_GLOBAL | hidden;
        link_program_symbol(builder, "t_", i, true, binding | BUSTER_LINK_SYMBOL_TLS, program);
    }
    builder->first_hook = builder->symbol_count;
    for (uint32_t i = 0; i < options->init_functions; i += 1)
    {
        link_program_symbol(builder, "init_", i, true, local_function, program);
    }
    for (uint32_t i = 0; i < options->fini_functions; i += 1)
    {
        link_program_symbol(builder, "fini_", i, true, local_function, program);
    }
    builder->first_string = builder->symbol_count;
    for (uint32_t i = 0; i < plan->string_count; i += 1)
    {
        link_program_symbol(builder, 0, 0, false, local_object, program);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Generating

static LinkProgramOptions link_program_default_options(void)
{
    LinkProgramOptions result = {
        .seed = 1,
        .units = 4,
        .functions = 64,
        .globals = 32,
        .thread_locals = 8,
        .strings = 8,
        .init_functions = 4,
        .fini_functions = 2,
        .filler = 8,
        .absolute = true,
        .sizes = true,
        .libc = false,
        .function_sections = true,
    };
    return result;
}

static bool link_program_object_path(const LinkProgram* program, uint32_t unit, const char* extension, char* buffer, uint64_t capacity)
{
    const int written = snprintf(buffer, capacity, "%s/unit_%u.%s", program->directory, unit, extension);
    return written > 0 && (uint64_t)written < capacity;
}

// Prints unit `unit`: the declarations of the undefined symbols that need them, its functions (unit 0's helpers first,
// then its workers and its init and fini functions in their numbers' order, as a compiler's objects have them), its
// data and the stack note. False, with program->problem, if the file can't be written.
static bool link_program_emit_unit(LinkProgramBuilder* builder, uint32_t unit, SymbolId* targets, int64_t* addends)
{
    LinkProgram* program = builder->program;
    const LinkProgramOptions* options = &builder->plan->options;
    char path[BUSTER_LINK_PROGRAM_DIRECTORY_BYTES + 32];
    builder->unit = unit;
    builder->file = link_program_object_path(program, unit, "s", path, sizeof(path)) ? fopen(path, "w") : 0;
    bool result = builder->file != 0;
    if (result && unit == 0)
    {
        fprintf(builder->file, "\t.weak\t%s\n", builder->symbols[builder->absent].name);
        const SymbolId linker[] = { builder->init_array_start, builder->init_array_end, builder->fini_array_start, builder->fini_array_end };
        for (uint32_t i = 0; !options->libc && i < BUSTER_ARRAY_LENGTH(linker); i += 1)
        {
            fprintf(builder->file, "\t.hidden\t%s\n", builder->symbols[linker[i]].name);
        }
        result = (options->libc || link_program_emit_start(builder)) && link_program_emit_main(builder) && link_program_emit_mix(builder) &&
                 link_program_emit_write_hex(builder);
    }
    for (uint32_t i = unit; result && i < options->functions; i += options->units)
    {
        result = link_program_emit_worker(builder, i);
    }
    for (uint32_t number = unit; result && number < options->init_functions; number += options->units)
    {
        result = link_program_emit_hook(builder, number, unit);
    }
    for (uint32_t number = unit; result && number < options->fini_functions; number += options->units)
    {
        result = link_program_emit_hook(builder, options->init_functions + number, unit);
    }
    if (result)
    {
        link_program_emit_data(builder, targets, addends);
        fputs("\t.section\t.note.GNU-stack,\"\",@progbits\n", builder->file);
    }
    const bool written = builder->file != 0 && !ferror(builder->file);
    const bool closed = builder->file != 0 && fclose(builder->file) == 0;
    builder->file = 0;
    if (result && !(written && closed))
    {
        program->problem = "a unit's assembly can't be written";
    }
    else if (!result && program->problem == 0)
    {
        program->problem = "a unit's assembly can't be opened";
    }
    return result && written && closed;
}

// Starts clang -c on the assembly at `source`, writing `object`, with its messages in `log`: the child's id, or -1.
static pid_t link_program_spawn_clang(char* source, char* object, const char* log)
{
    pid_t result = -1;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) == 0)
    {
        char* arguments[] = { (char*)"clang", (char*)"-c", source, (char*)"-o", object, 0 };
        const bool ready = posix_spawn_file_actions_addopen(&actions, 1, log, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 && posix_spawn_file_actions_adddup2(&actions, 1, 2) == 0;
        pid_t child = -1;
        if (ready && posix_spawnp(&child, arguments[0], &actions, 0, arguments, environ) == 0)
        {
            result = child;
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    return result;
}

// Starts clang -c on unit `unit`'s assembly, its messages in unit_N.log: the child's id, or -1.
static pid_t link_program_spawn(const LinkProgram* program, uint32_t unit)
{
    char source[BUSTER_LINK_PROGRAM_DIRECTORY_BYTES + 32];
    char object[BUSTER_LINK_PROGRAM_DIRECTORY_BYTES + 32];
    char log[BUSTER_LINK_PROGRAM_DIRECTORY_BYTES + 32];
    const bool named = link_program_object_path(program, unit, "s", source, sizeof(source)) && link_program_object_path(program, unit, "o", object, sizeof(object)) &&
                       link_program_object_path(program, unit, "log", log, sizeof(log));
    return named ? link_program_spawn_clang(source, object, log) : -1;
}

// Assembles every unit with clang, as many at once as this process may use CPUs, each waited for in the order they
// started. False, with program->problem, if one fails.
static bool link_program_assemble(LinkProgram* program)
{
    const uint32_t units = program->options.units;
    const uint32_t usable = lane_cpu_count();
    const uint32_t most = usable < units ? usable : units;
    pid_t* children = BUSTER_ARENA_PUSH_ARRAY(&program->work, pid_t, units);
    bool result = children != 0;
    uint32_t started = 0;
    for (uint32_t waited = 0; children != 0 && waited < units; waited += 1)
    {
        while (started < units && started < waited + most)
        {
            children[started] = result ? link_program_spawn(program, started) : -1;
            result = result && children[started] > 0;
            started += 1;
        }
        int status = 0;
        const bool reaped = children[waited] > 0 && waitpid(children[waited], &status, 0) == children[waited];
        result = result && reaped && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    if (!result)
    {
        program->problem = "clang couldn't assemble a unit (see its unit_N.log)";
    }
    return result;
}

static String8 link_program_read_unit(const LinkProgram* program, uint32_t unit, Arena* arena)
{
    char path[BUSTER_LINK_PROGRAM_DIRECTORY_BYTES + 32];
    String8 result = { 0 };
    const int fd = link_program_object_path(program, unit, "o", path, sizeof(path)) ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    struct stat stats;
    if (fd != -1 && fstat(fd, &stats) == 0)
    {
        const uint64_t length = (uint64_t)stats.st_size;
        char* bytes = arena_push(arena, length, 64);
        uint64_t done = 0;
        while (bytes != 0 && done < length)
        {
            const ssize_t count = read(fd, bytes + done, length - done);
            done += count > 0 ? (uint64_t)count : 0;
            bytes = count > 0 ? bytes : 0;
        }
        if (bytes != 0)
        {
            result.pointer = bytes;
            result.length = length;
        }
    }
    if (fd != -1)
    {
        close(fd);
    }
    return result;
}

static bool link_program_copy_object(const LinkProgram* program, uint32_t unit, const char* destination)
{
    Arena scratch = arena_reserve(1ull << 34);
    const String8 bytes = scratch.base != 0 ? link_program_read_unit(program, unit, &scratch) : (String8){ 0 };
    const int fd = bytes.pointer != 0 ? open(destination, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666) : -1;
    uint64_t written = 0;
    bool result = fd != -1;
    while (result && written < bytes.length)
    {
        const ssize_t count = write(fd, bytes.pointer + written, bytes.length - written);
        written += count > 0 ? (uint64_t)count : 0;
        result = count > 0;
    }
    result = fd != -1 && close(fd) == 0 && result;
    arena_release(&scratch);
    return result;
}

// The bytes the program's objects take, a bound on what the bytes arena and the names need.
static uint64_t link_program_object_bytes(const LinkProgram* program)
{
    char path[BUSTER_LINK_PROGRAM_DIRECTORY_BYTES + 32];
    uint64_t result = 0;
    for (uint32_t unit = 0; unit < program->options.units; unit += 1)
    {
        struct stat stats;
        const bool found = link_program_object_path(program, unit, "o", path, sizeof(path)) && stat(path, &stats) == 0;
        result += found ? (uint64_t)stats.st_size + 64 : 0;
    }
    return result;
}

// Imports every unit's object into program->link, unit u's as unit u, its symbols the program's.
static bool link_program_import(LinkProgram* program)
{
    const uint32_t units = program->options.units;
    const uint64_t total = link_program_object_bytes(program);
    program->bytes = arena_reserve(total + 4096);
    String8* objects = BUSTER_ARENA_PUSH_ARRAY(&program->work, String8, units);
    bool result = program->bytes.base != 0 && objects != 0;
    LinkCapacity capacity = { 0 };
    for (uint32_t unit = 0; result && unit < units; unit += 1)
    {
        objects[unit] = link_program_read_unit(program, unit, &program->bytes);
        LinkCapacity own = { 0 };
        result = objects[unit].pointer != 0 && import_object_capacity(objects[unit], &own, 0).error == IMPORT_ERROR_NONE;
        capacity.names += own.names;
        capacity.atoms += own.atoms;
        capacity.symbols += own.symbols;
        capacity.fixups += own.fixups;
        capacity.wide_addends += own.wide_addends;
        capacity.priorities += own.priorities;
    }
    if (result)
    {
        program->tables = arena_reserve(link_capacity_bytes(capacity));
        program->names = arena_reserve(2 * total + 64 * ((uint64_t)capacity.names + 1));
        result = program->tables.base != 0 && program->names.base != 0 && link_initialize(&program->link, &program->tables, &program->names, capacity);
    }
    for (uint32_t unit = 0; result && unit < units; unit += 1)
    {
        const uint64_t mark = program->work.length;
        ImportObject object;
        result = import_object(&program->link, objects[unit], unit, BUSTER_LINK_SOURCE_PROGRAM, &program->work, &object).error == IMPORT_ERROR_NONE;
        arena_pop_to(&program->work, mark);
    }
    if (!result)
    {
        program->problem = "the units' objects don't import";
    }
    return result;
}

// Whether a link's name is `name`.
static bool link_program_named(const Link* link, NameId name, const char* text)
{
    const uint64_t length = strlen(text);
    return name != 0 && link->names.length[name] == length && memcmp(link->names.bytes[name], text, length) == 0;
}

// Binds the units' references, as a linker resolves them: each fixup to an undefined symbol that another unit defines
// (a global of the same name) goes to that definition. Then the undefined symbols that remain are the ones the program's
// builder says another provides: libc's (RUNTIME_SHARED), the linker's (LINKER, hidden) and buster_absent (NONE).
// The undefined symbols that the units' definitions replaced become unreferenced local copies of them. A table of the
// defined globals by name's hash, open-addressed, finds each definition.
static bool link_program_bind(LinkProgram* program, const LinkProgramBuilder* builder)
{
    Link* link = &program->link;
    const uint32_t count = link->symbols.count;
    uint64_t slots = 16;
    while (slots < 2ull * count)
    {
        slots *= 2;
    }
    SymbolId* table = BUSTER_ARENA_PUSH_ARRAY(&program->work, SymbolId, slots);
    SymbolId* bound = BUSTER_ARENA_PUSH_ARRAY(&program->work, SymbolId, count);
    bool result = table != 0 && bound != 0;
    if (result)
    {
        memset(table, 0, slots * sizeof(SymbolId));
        for (SymbolId symbol = 1; symbol < count; symbol += 1)
        {
            const NameId name = link->symbols.name[symbol];
            const bool global = (link->symbols.flags[symbol] & BUSTER_LINK_SYMBOL_BINDING) != BUSTER_LINK_SYMBOL_LOCAL;
            if (name != 0 && global && link->symbols.atom[symbol] != 0)
            {
                uint64_t slot = link_hash(link->names.bytes[name], link->names.length[name]) & (slots - 1);
                while (table[slot] != 0)
                {
                    slot = (slot + 1) & (slots - 1);
                }
                table[slot] = symbol;
            }
        }
        for (SymbolId symbol = 0; symbol < count; symbol += 1)
        {
            const NameId name = link->symbols.name[symbol];
            SymbolId found = symbol;
            if (symbol != 0 && name != 0 && link->symbols.atom[symbol] == 0)
            {
                const uint64_t length = link->names.length[name];
                uint64_t slot = link_hash(link->names.bytes[name], length) & (slots - 1);
                while (table[slot] != 0)
                {
                    const NameId other = link->symbols.name[table[slot]];
                    found = link->names.length[other] == length && memcmp(link->names.bytes[other], link->names.bytes[name], length) == 0 ? table[slot] : found;
                    slot = (slot + 1) & (slots - 1);
                }
            }
            bound[symbol] = found;
        }
        for (FixupId fixup = 1; fixup < link->fixups.count; fixup += 1)
        {
            link->fixups.target[fixup] = bound[link->fixups.target[fixup]];
        }
        // The undefined symbols the definitions replaced, which nothing refers to now, become local copies of them, so
        // that no strong undefined symbol of the program's own is left.
        for (SymbolId symbol = 1; result && symbol < count; symbol += 1)
        {
            const SymbolId definition = bound[symbol];
            if (definition != symbol)
            {
                const uint8_t flags = (uint8_t)((link->symbols.flags[definition] & ~(BUSTER_LINK_SYMBOL_BINDING | BUSTER_LINK_SYMBOL_VISIBILITY)) | BUSTER_LINK_SYMBOL_LOCAL);
                link->symbols.flags[symbol] = flags;
                link->symbols.source[symbol] = link->symbols.source[definition];
                result = link_define_symbol(link, symbol, link->symbols.atom[definition], link->symbols.value[definition], link->symbols.size[definition]);
            }
        }
        // What provides the undefined symbols that remain: the builder's symbol of the same name, among the few that
        // the program doesn't define (they come before the workers).
        for (SymbolId symbol = 1; symbol < count; symbol += 1)
        {
            const NameId name = link->symbols.name[symbol];
            const bool undefined = name != 0 && link->symbols.atom[symbol] == 0 && bound[symbol] == symbol;
            for (SymbolId own = 1; undefined && own < builder->first_worker; own += 1)
            {
                const LinkProgramSymbol* entry = &builder->symbols[own];
                if (entry->source != BUSTER_LINK_SOURCE_PROGRAM && link_program_named(link, name, entry->name))
                {
                    link->symbols.source[symbol] = entry->source;
                    link->symbols.flags[symbol] = entry->flags;
                }
            }
        }
    }
    if (!result)
    {
        program->problem = "out of memory for the binding";
    }
    return result;
}

// The work arena's capacity: the plan's arrays, which grow with the counts, and the code being built.
#define BUSTER_LINK_PROGRAM_WORK_BYTES (16ull << 30)

static bool link_program_generate(LinkProgram* program, LinkProgramOptions options)
{
    *program = (LinkProgram){
        .options = options,
    };
    const uint32_t maximum = BUSTER_LINK_PROGRAM_MAX_COUNT;
    const bool valid = options.units >= 1 && options.units <= maximum && options.functions >= 1 && options.functions <= maximum && options.globals >= 1 &&
                       options.globals <= maximum && options.thread_locals >= 1 && options.thread_locals <= maximum && options.strings >= 1 &&
                       options.strings <= maximum && (uint64_t)options.units * options.strings <= maximum && options.init_functions <= maximum &&
                       options.fini_functions <= maximum && options.filler <= BUSTER_LINK_PROGRAM_MAX_FILLER &&
                       (!options.shared || (options.libc && !options.absolute));
    bool result = valid;
    program->problem = valid ? 0 : "the options are out of range";
    if (result)
    {
        program->work = arena_reserve(BUSTER_LINK_PROGRAM_WORK_BYTES);
        const int written = snprintf(program->directory, sizeof(program->directory), "%s/buster-program-XXXXXX", oracle_temporary_directory());
        result = program->work.base != 0 && written > 0 && (uint64_t)written < sizeof(program->directory) && mkdtemp(program->directory) != 0;
        program->problem = result ? 0 : "the program's directory can't be made";
        program->directory[0] = result ? program->directory[0] : 0;
    }
    LinkProgramBuilder* builder = 0;
    SymbolId* targets = 0;
    int64_t* addends = 0;
    if (result)
    {
        program->plan = BUSTER_ARENA_PUSH_ARRAY(&program->work, LinkProgramPlan, 1);
        builder = BUSTER_ARENA_PUSH_ARRAY(&program->work, LinkProgramBuilder, 1);
        LinkProgramCode* code = BUSTER_ARENA_PUSH_ARRAY(&program->work, LinkProgramCode, 1);
        result = program->plan != 0 && builder != 0 && code != 0 && link_program_plan(program->plan, &program->work, options);
        const uint32_t hooks = options.init_functions + options.fini_functions;
        const uint32_t capacity = options.functions + options.globals + options.thread_locals + hooks + (result ? program->plan->string_count : 0) + 32;
        LinkProgramSymbol* symbols = result ? BUSTER_ARENA_PUSH_ARRAY(&program->work, LinkProgramSymbol, capacity) : 0;
        // The longest table: buster_functions, buster_globals and its constant pointers, or buster_far.
        const uint64_t table = (uint64_t)options.functions + options.globals + BUSTER_LINK_PROGRAM_CONSTANT_POINTERS + BUSTER_LINK_PROGRAM_FAR_POINTERS;
        targets = result ? BUSTER_ARENA_PUSH_ARRAY(&program->work, SymbolId, table) : 0;
        addends = result ? BUSTER_ARENA_PUSH_ARRAY(&program->work, int64_t, table) : 0;
        result = result && symbols != 0 && targets != 0 && addends != 0;
        program->problem = result ? 0 : "out of memory for the plan";
        if (result)
        {
            *builder = (LinkProgramBuilder){
                .program = program,
                .plan = program->plan,
                .code = code,
                .symbols = symbols,
                .symbol_capacity = capacity,
            };
            link_program_add_symbols(builder);
        }
    }
    for (uint32_t unit = 0; result && unit < options.units; unit += 1)
    {
        result = link_program_emit_unit(builder, unit, targets, addends);
    }
    result = result && link_program_assemble(program) && (options.files_only || (link_program_import(program) && link_program_bind(program, builder)));
    if (result)
    {
        result = link_program_run_model(program->plan, &program->work, program->output);
        program->problem = result ? 0 : "out of memory for the model";
    }
    if (result && !options.files_only)
    {
        // The entry and the code's bytes.
        const char* entry = options.shared ? "buster_library_main" : options.libc ? "main" : "_start";
        for (SymbolId symbol = 1; symbol < program->link.symbols.count; symbol += 1)
        {
            const bool defined = program->link.symbols.atom[symbol] != 0;
            program->entry = defined && link_program_named(&program->link, program->link.symbols.name[symbol], entry) ? symbol : program->entry;
        }
        for (AtomId atom = 1; atom < program->link.atoms.count; atom += 1)
        {
            program->code_bytes += program->link.atoms.class[atom] == BUSTER_LINK_CLASS_TEXT ? program->link.atoms.size[atom] : 0;
        }
        result = program->entry != 0 && link_check(&program->link) == LINK_ERROR_NONE;
        program->problem = result ? 0 : "the representation refused the program";
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// Objects of a link made by hand: GNU as source of a link's units, which clang assembles (link_program_write_link), for
// a test or benchmark that builds its link itself and needs it as objects. (#5396 deleted the object writer, which
// wrote them; this is test-link's --print-assembly before then.)

// The section each class's atoms go to in an object, as GNU as's directive, and the relocation each fixup kind gets.
static const char* const link_program_sections[BUSTER_LINK_CLASS_COUNT] = {
    [BUSTER_LINK_CLASS_NONE] = 0,
    [BUSTER_LINK_CLASS_RODATA] = ".section .rodata,\"a\",@progbits",
    [BUSTER_LINK_CLASS_STRINGS] = ".section .rodata.str1.1,\"aMS\",@progbits,1",
    [BUSTER_LINK_CLASS_EH_FRAME] = ".section .eh_frame,\"a\",@unwind",
    [BUSTER_LINK_CLASS_TEXT] = ".section .text,\"ax\",@progbits",
    [BUSTER_LINK_CLASS_INIT] = ".section .init,\"ax\",@progbits",
    [BUSTER_LINK_CLASS_FINI] = ".section .fini,\"ax\",@progbits",
    [BUSTER_LINK_CLASS_TDATA] = ".section .tdata,\"awT\",@progbits",
    [BUSTER_LINK_CLASS_TBSS] = ".section .tbss,\"awT\",@nobits",
    [BUSTER_LINK_CLASS_INIT_ARRAY] = ".section .init_array,\"aw\",@init_array",
    [BUSTER_LINK_CLASS_FINI_ARRAY] = ".section .fini_array,\"aw\",@fini_array",
    [BUSTER_LINK_CLASS_DATA_RELRO] = ".section .data.rel.ro,\"aw\",@progbits",
    [BUSTER_LINK_CLASS_DATA] = ".section .data,\"aw\",@progbits",
    [BUSTER_LINK_CLASS_BSS] = ".section .bss,\"aw\",@nobits",
    [BUSTER_LINK_CLASS_EXCEPT_TABLE] = ".section .gcc_except_table,\"a\",@progbits",
    [BUSTER_LINK_CLASS_PREINIT_ARRAY] = ".section .preinit_array,\"aw\",@preinit_array",
};
static const char* const link_program_relocations[BUSTER_LINK_FIXUP_KINDS] = {
    [BUSTER_LINK_FIXUP_NONE] = 0,
    [BUSTER_LINK_FIXUP_CALL] = "R_X86_64_PLT32",
    [BUSTER_LINK_FIXUP_CALL_GOT] = "R_X86_64_GOTPCRELX",
    [BUSTER_LINK_FIXUP_LOAD_GOT] = "R_X86_64_REX_GOTPCRELX",
    [BUSTER_LINK_FIXUP_GOTPCREL] = "R_X86_64_GOTPCREL",
    [BUSTER_LINK_FIXUP_PC32] = "R_X86_64_PC32",
    [BUSTER_LINK_FIXUP_TPOFF32] = "R_X86_64_TPOFF32",
    [BUSTER_LINK_FIXUP_GOTTPOFF] = "R_X86_64_GOTTPOFF",
    [BUSTER_LINK_FIXUP_ABS64] = "R_X86_64_64",
    [BUSTER_LINK_FIXUP_PC64] = "R_X86_64_PC64",
    [BUSTER_LINK_FIXUP_ABS32] = "R_X86_64_32",
    [BUSTER_LINK_FIXUP_ABS32S] = "R_X86_64_32S",
    [BUSTER_LINK_FIXUP_SIZE32] = "R_X86_64_SIZE32",
    [BUSTER_LINK_FIXUP_SIZE64] = "R_X86_64_SIZE64",
    [BUSTER_LINK_FIXUP_TLSGD] = "R_X86_64_TLSGD",
    [BUSTER_LINK_FIXUP_TLSLD] = "R_X86_64_TLSLD",
    [BUSTER_LINK_FIXUP_DTPOFF32] = "R_X86_64_DTPOFF32",
    [BUSTER_LINK_FIXUP_TPOFF64] = "R_X86_64_TPOFF64",
    [BUSTER_LINK_FIXUP_DTPOFF64] = "R_X86_64_DTPOFF64",
    [BUSTER_LINK_FIXUP_GOTPC32] = "R_X86_64_GOTPC32",
    [BUSTER_LINK_FIXUP_GOT64] = "R_X86_64_GOT64",
    [BUSTER_LINK_FIXUP_GOTPC64] = "R_X86_64_GOTPC64",
    [BUSTER_LINK_FIXUP_GOTOFF64] = "R_X86_64_GOTOFF64",
    [BUSTER_LINK_FIXUP_PLTOFF64] = "R_X86_64_PLTOFF64",
    [BUSTER_LINK_FIXUP_ABS8] = "R_X86_64_8",
    [BUSTER_LINK_FIXUP_ABS16] = "R_X86_64_16",
    [BUSTER_LINK_FIXUP_PC8] = "R_X86_64_PC8",
    [BUSTER_LINK_FIXUP_PC16] = "R_X86_64_PC16",
    [BUSTER_LINK_FIXUP_GOT32] = "R_X86_64_GOT32",
    [BUSTER_LINK_FIXUP_GOTPC32_TLSDESC] = "R_X86_64_GOTPC32_TLSDESC",
    [BUSTER_LINK_FIXUP_TLSDESC_CALL] = "R_X86_64_TLSDESC_CALL",
};

// A symbol's name in the source: its own, or .Lsym_ and its id without one (a label that stays out of the object's
// symbol table, but where GNU as keeps it for a relocation into a SHF_MERGE section).
static void link_program_print_name(FILE* file, const Link* link, SymbolId symbol)
{
    const NameId name = link->symbols.name[symbol];
    if (name != 0)
    {
        fprintf(file, "%.*s", (int)link->names.length[name], (const char*)link->names.bytes[name]);
    }
    else
    {
        fprintf(file, ".Lsym_%u", symbol);
    }
}

// A named symbol's binding, visibility, type and size, as directives: all of them for a definition, and for a symbol
// that the unit refers to without defining it, what its undefined symbol needs (a weak binding, a visibility and a TLS
// type, which linkers check against the definition's).
static void link_program_print_link_attributes(FILE* file, const Link* link, SymbolId symbol, bool defined)
{
    static const char* const visibilities[] = { 0, ".internal", ".hidden", ".protected" };
    const uint8_t flags = link->symbols.flags[symbol];
    const uint8_t binding = flags & BUSTER_LINK_SYMBOL_BINDING;
    const uint8_t type = flags & BUSTER_LINK_SYMBOL_TYPE;
    const char* visibility = visibilities[flags >> BUSTER_LINK_SYMBOL_VISIBILITY_SHIFT];
    const char* type_name = type == BUSTER_LINK_SYMBOL_FUNCTION ? "@function" : type == BUSTER_LINK_SYMBOL_OBJECT ? "@object" : type == BUSTER_LINK_SYMBOL_TLS ? "@tls_object" : 0;
    const char* binding_directive = binding == BUSTER_LINK_SYMBOL_WEAK ? ".weak" : binding == BUSTER_LINK_SYMBOL_GLOBAL && defined ? ".globl" : 0;
    if (binding_directive != 0)
    {
        fprintf(file, "    %s ", binding_directive);
        link_program_print_name(file, link, symbol);
        fprintf(file, "\n");
    }
    if (visibility != 0)
    {
        fprintf(file, "    %s ", visibility);
        link_program_print_name(file, link, symbol);
        fprintf(file, "\n");
    }
    if (type_name != 0 && (defined || type == BUSTER_LINK_SYMBOL_TLS))
    {
        fprintf(file, "    .type ");
        link_program_print_name(file, link, symbol);
        fprintf(file, ", %s\n", type_name);
    }
    if (defined)
    {
        fprintf(file, "    .size ");
        link_program_print_name(file, link, symbol);
        fprintf(file, ", %llu\n", (unsigned long long)link->symbols.size[symbol]);
    }
}

// Bytes `begin` to `end` of an atom: .byte lines, or .zero for a zero-fill atom.
static void link_program_print_bytes(FILE* file, const uint8_t* bytes, uint64_t begin, uint64_t end)
{
    if (bytes == 0 && end > begin)
    {
        fprintf(file, "    .zero %llu\n", (unsigned long long)(end - begin));
    }
    for (uint64_t line = begin; bytes != 0 && line < end; line += 16)
    {
        const uint64_t line_end = end - line > 16 ? line + 16 : end;
        fprintf(file, "    .byte 0x%02x", bytes[line]);
        for (uint64_t i = line + 1; i < line_end; i += 1)
        {
            fprintf(file, ",0x%02x", bytes[i]);
        }
        fprintf(file, "\n");
    }
}

// Writes one unit as GNU as source: each of its atoms in its class's section, at its alignment, as its bytes with a
// label at each symbol defined there (`defined` holds the symbols of atom a, by value, from defined_begin[a] to
// defined_begin[a + 1]) and a .reloc for each of its fixups; then the attributes of the named symbols it defines, and
// of those it refers to without defining them (`declared` holds the unit + 1 that last declared each).
static bool link_program_print_unit(const char* path, const Link* link, uint32_t unit, const SymbolId* defined, const uint32_t* defined_begin, uint32_t* declared)
{
    const LinkAtoms* atoms = &link->atoms;
    const LinkSymbols* symbols = &link->symbols;
    const LinkFixups* fixups = &link->fixups;
    FILE* file = fopen(path, "w");
    for (AtomId atom = 1; file != 0 && atom < atoms->count; atom += 1)
    {
        if (atoms->unit[atom] == unit)
        {
            fprintf(file, "    %s\n    .p2align %u\n.Latom_%u:\n", link_program_sections[atoms->class[atom]], atoms->alignment_log2[atom], atom);
            uint64_t cursor = 0;
            for (uint32_t i = defined_begin[atom]; i < defined_begin[atom + 1]; i += 1)
            {
                link_program_print_bytes(file, atoms->bytes[atom], cursor, symbols->value[defined[i]]);
                cursor = symbols->value[defined[i]];
                link_program_print_name(file, link, defined[i]);
                fprintf(file, ":\n");
            }
            link_program_print_bytes(file, atoms->bytes[atom], cursor, atoms->size[atom]);
            for (uint32_t i = 0; i < atoms->fixup_count[atom]; i += 1)
            {
                const FixupId fixup = atoms->fixup_begin[atom] + i;
                fprintf(file, "    .reloc .Latom_%u+%u, %s, ", atom, fixups->offset[fixup], link_program_relocations[fixups->kind[fixup] & BUSTER_LINK_FIXUP_KIND]);
                link_program_print_name(file, link, fixups->target[fixup]);
                fprintf(file, "%+lld\n", (long long)link_fixup_addend(link, fixup));
            }
        }
    }
    for (SymbolId symbol = 1; file != 0 && symbol < symbols->count; symbol += 1)
    {
        const AtomId atom = symbols->atom[symbol];
        if (atom != 0 && atoms->unit[atom] == unit && symbols->name[symbol] != 0)
        {
            link_program_print_link_attributes(file, link, symbol, true);
        }
    }
    for (AtomId atom = 1; file != 0 && atom < atoms->count; atom += 1)
    {
        for (uint32_t i = 0; atoms->unit[atom] == unit && i < atoms->fixup_count[atom]; i += 1)
        {
            const SymbolId target = fixups->target[atoms->fixup_begin[atom] + i];
            const AtomId target_atom = symbols->atom[target];
            if ((target_atom == 0 || atoms->unit[target_atom] != unit) && declared[target] != unit + 1)
            {
                link_program_print_link_attributes(file, link, target, false);
                declared[target] = unit + 1;
            }
        }
    }
    bool result = file != 0;
    if (result)
    {
        fprintf(file, "    .section .note.GNU-stack,\"\",@progbits\n");
        result = ferror(file) == 0;
        result = fclose(file) == 0 && result;
    }
    if (!result)
    {
        fprintf(stderr, "can't write %s\n", path);
    }
    return result;
}


// Writes the link's units as objects, unit u's as `objects[u]` (directory/prefix_u<u>.o), from its assembly
// (directory/prefix_u<u>.s, which clang assembles, its messages in .log). Whether every unit's object was written.
static __attribute__((unused)) bool link_program_write_link(const Link* link, uint32_t units, const char* directory, const char* prefix, char (*objects)[BUSTER_LINK_PROGRAM_PATH_BYTES],
                                                          Arena* arena)
{
    const uint64_t length = arena->length;
    uint32_t* defined_begin = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->atoms.count + 1);
    uint32_t* next = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->atoms.count);
    SymbolId* defined = BUSTER_ARENA_PUSH_ARRAY(arena, SymbolId, link->symbols.count);
    uint32_t* declared = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, link->symbols.count);
    bool result = defined_begin != 0 && next != 0 && defined != 0 && declared != 0;
    if (result)
    {
        // The symbols by atom, counted, placed and filled, and then by value within an atom.
        memset(defined_begin, 0, (link->atoms.count + 1) * sizeof(*defined_begin));
        memset(declared, 0, link->symbols.count * sizeof(*declared));
        for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
        {
            const AtomId atom = link->symbols.atom[symbol];
            defined_begin[atom + 1] += atom != 0 ? 1 : 0;
        }
        for (AtomId atom = 1; atom <= link->atoms.count; atom += 1)
        {
            defined_begin[atom] += defined_begin[atom - 1];
            next[atom - 1] = defined_begin[atom - 1];
        }
        for (SymbolId symbol = 1; symbol < link->symbols.count; symbol += 1)
        {
            const AtomId atom = link->symbols.atom[symbol];
            if (atom != 0)
            {
                defined[next[atom]] = symbol;
                next[atom] += 1;
            }
        }
        for (AtomId atom = 1; atom < link->atoms.count; atom += 1)
        {
            for (uint32_t i = defined_begin[atom] + 1; i < defined_begin[atom + 1]; i += 1)
            {
                const SymbolId symbol = defined[i];
                uint32_t j = i;
                while (j > defined_begin[atom] && link->symbols.value[defined[j - 1]] > link->symbols.value[symbol])
                {
                    defined[j] = defined[j - 1];
                    j -= 1;
                }
                defined[j] = symbol;
            }
        }
    }
    for (uint32_t unit = 0; result && unit < units; unit += 1)
    {
        char source[BUSTER_LINK_PROGRAM_PATH_BYTES];
        char log[BUSTER_LINK_PROGRAM_PATH_BYTES];
        snprintf(source, sizeof(source), "%s/%s_u%u.s", directory, prefix, unit);
        snprintf(log, sizeof(log), "%s/%s_u%u.log", directory, prefix, unit);
        snprintf(objects[unit], BUSTER_LINK_PROGRAM_PATH_BYTES, "%s/%s_u%u.o", directory, prefix, unit);
        result = link_program_print_unit(source, link, unit, defined, defined_begin, declared);
        const pid_t child = result ? link_program_spawn_clang(source, objects[unit], log) : -1;
        int status = 0;
        result = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    arena_pop_to(arena, length);
    return result;
}

static void link_program_release(LinkProgram* program)
{
    // The directory's files: each unit's assembly, object and log.
    static const char* const extensions[] = { "s", "o", "log" };
    for (uint32_t unit = 0; program->directory[0] != 0 && !program->options.keep && unit < program->options.units; unit += 1)
    {
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(extensions); i += 1)
        {
            char path[BUSTER_LINK_PROGRAM_DIRECTORY_BYTES + 32];
            if (link_program_object_path(program, unit, extensions[i], path, sizeof(path)))
            {
                unlink(path);
            }
        }
    }
    if (program->directory[0] != 0 && !program->options.keep)
    {
        rmdir(program->directory);
    }
    arena_release(&program->tables);
    arena_release(&program->names);
    arena_release(&program->bytes);
    arena_release(&program->work);
    *program = (LinkProgram){ 0 };
}
