// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of resolve.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/runtime.h>
#include <buster/linker/resolve.h>
#include <tests/linker/link_program.h>

#define BUSTER_FOREIGN_TEST_PATH_BYTES 4096

#define BUSTER_FOREIGN_TEST_MAX_ARGUMENTS 4096
typedef char ForeignTestPath[BUSTER_FOREIGN_TEST_PATH_BYTES];
// The lane counts every resolution runs with.
extern const uint32_t foreign_test_lanes[4];

typedef struct ForeignTestTally ForeignTestTally;
struct ForeignTestTally
{
    const char* check;
    uint64_t checked;
    uint64_t failures;
    // A tally of differences the case documents, counted but not printed.
    bool quiet;
};

void foreign_test_expect(ForeignTestTally* tally, bool condition, const char* what, const char* detail);

uint32_t foreign_test_frame_count(const Link* link, AtomId atom);

bool foreign_test_report(const ForeignTestTally* tally);

// ---------------------------------------------------------------------------------------------------------------------
// Resolving
//
// A case is a command line (the arguments foreign_arguments reads). foreign_test_resolve resolves it by both paths and
// with every lane count, checks that every description is the first's, and keeps the exact path's on one lane in
// `kept` for the caller's checks. Its partitions aim at BUSTER_FOREIGN_TEST_PARTITION_RECORDS records each, so that
// the cases' few records spread over many partitions, and so over every lane.

#define BUSTER_FOREIGN_TEST_PARTITION_RECORDS 16

bool foreign_test_command(ForeignCommand* command, char** arguments, uint32_t count, Arena* arena);

uint32_t foreign_test_name(const Foreign* foreign, const char* text);

String8 foreign_test_read(Arena* arena, const char* path);

bool foreign_test_write(const char* path, const void* bytes, uint64_t size);

void foreign_test_header(char* header, const char* name, uint64_t size);

bool foreign_test_write_archive(const char* path, char* const* members, uint32_t count, bool thin, Arena* arena);

bool foreign_test_symbol_value(String8 executable, const char* name, uint64_t* value);

const ForeignSymbols* foreign_test_symbols(const Foreign* foreign, uint32_t symbol, uint32_t* at);

// ---------------------------------------------------------------------------------------------------------------------
// Generated programs
//
// test-link's sets of options, each program as objects (one per unit, which clang assembles) and resolved four
// ways: every unit an object on the command line; the units after the first in an archive after it; split between an
// archive and a thin archive; and an archive before the objects, which needs lld's back references. Each resolution's
// every name must be defined (but libc's, for the sets that call it, which bind to libc.so.6), every unit's object
// loaded where an archive holds it and something refers to it, and with --cross-check, the linkers must agree: the
// static programs linked -static -e _start, those that call libc as a PIE against the system's crt objects and libc.

typedef struct ForeignTestSystem ForeignTestSystem;
struct ForeignTestSystem
{
    // The crt objects (Scrt1.o, crti.o, crtbeginS.o, crtendS.o, crtn.o) and the -L directories GCC's driver searches.
    char objects[RUNTIME_OBJECTS][BUSTER_FOREIGN_TEST_PATH_BYTES];
    char directories[3][BUSTER_FOREIGN_TEST_PATH_BYTES + 2];
    bool found;
};

void foreign_test_system(ForeignTestSystem* system);

// A command line: the arguments for the resolution, and the linkers' (the same with their own options first).
typedef struct ForeignTestLine ForeignTestLine;
struct ForeignTestLine
{
    char* ours[BUSTER_FOREIGN_TEST_MAX_ARGUMENTS];
    uint32_t our_count;
    char* theirs[BUSTER_FOREIGN_TEST_MAX_ARGUMENTS];
    uint32_t their_count;
};

void foreign_test_add(ForeignTestLine* line, char* argument, bool ours, bool theirs);

void foreign_test_pie_begin(ForeignTestLine* line, ForeignTestSystem* system);

void foreign_test_pie_end(ForeignTestLine* line, ForeignTestSystem* system);

bool foreign_test_write_program(const LinkProgram* program, uint32_t unit_count, const char* directory, const char* name, ForeignTestPath* paths, Arena* arena);

char* foreign_test_path(const char* directory, const char* name, Arena* arena);

char* foreign_test_archive(const char* directory, const char* name, const char* const* objects, uint32_t count, bool thin, Arena* arena);

// ---------------------------------------------------------------------------------------------------------------------
// Malformed inputs and page edges
//
// Inputs the resolution must refuse, each naming its place (the failure's error, input, member, and the reader's
// error, section, symbol and offset), made from a compiled object by changing one field: a local symbol among the
// global ones; a global SECTION symbol; a section index past the table; a common symbol aligned to 3; a name past the
// string table; the symbol table's first global past its count; a relocation section linked to another section than
// the symbol table, two for one section, and an SHT_REL section; an archive member's header broken (refused when the
// member loads, not before), a thin archive's member missing, and a member that isn't an object; a script that doesn't
// parse, a -l name no directory has, a missing file and an unknown option. Then page edges: each input given to the
// resolution in memory, ending at a PROT_NONE page: every prefix of an object and of an archive, and the object with
// each byte set to 0, 0xff and a random value, and after a whole object a --whole-archive member that is a prefix of
// one and an object whose section table lies across or past its end (the header pass's lookahead, #4393), which each
// path must resolve alike or refuse alike, without reading past the end (a read there faults).

// Room for an input that ends at a page's end, before a PROT_NONE page.
typedef struct ForeignTestEdge ForeignTestEdge;
struct ForeignTestEdge
{
    uint8_t* mapping;
    uint64_t mapping_size;
    uint8_t* end;
};

bool foreign_test_edge(ForeignTestEdge* edge, uint64_t capacity);

void foreign_test_edge_release(ForeignTestEdge* edge);

int run_foreign_tests(int argc, char** argv);
