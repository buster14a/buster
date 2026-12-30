// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of link_program.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/link.h>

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
LinkProgramOptions link_program_default_options(void);
// Generates the program the options describe: its files in a new directory, and its link in `program`, whose arenas it
// reserves. Returns false, with program->problem (and program->link.error if the representation refused a record), if
// the options are out of range, a file can't be written, clang fails or memory runs out; release the program either
// way.
bool link_program_generate(LinkProgram* program, LinkProgramOptions options);
// The path of unit `unit`'s file with `extension` ("s", "o"), in `buffer`: false if it doesn't fit.
bool link_program_object_path(const LinkProgram* program, uint32_t unit, const char* extension, char* buffer, uint64_t capacity);
// Copies unit `unit`'s object to `destination`: whether every byte was written.
bool link_program_copy_object(const LinkProgram* program, uint32_t unit, const char* destination);
// Unit `unit`'s object's bytes, read into `arena`, or empty if it can't be read.
String8 link_program_read_unit(const LinkProgram* program, uint32_t unit, Arena* arena);
// Releases the program's memory and, unless LinkProgramOptions.keep, removes its directory.
void link_program_release(LinkProgram* program);

#define BUSTER_LINK_PROGRAM_CONSTANTS 16
// buster_globals' entries into buster_constants, and buster_far's entries.
#define BUSTER_LINK_PROGRAM_CONSTANT_POINTERS 4
#define BUSTER_LINK_PROGRAM_FAR_POINTERS 4

// The globals that link_program_emit_kinds reads, one for each of GOTPCREL, PC64, SIZE32, SIZE64, ABS32, ABS32S and
// ABS64 (in code).
#define BUSTER_LINK_PROGRAM_KIND_GLOBALS 7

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

uint64_t link_program_scramble(uint64_t x);

uint32_t link_program_below(uint64_t* state, uint32_t bound);
