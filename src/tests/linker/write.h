// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of write.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/write.h>
#include <elf.h>
#include <sys/types.h>

#define BUSTER_EXECUTABLE_TEST_OUTPUT_BYTES 256

#define BUSTER_EXECUTABLE_TEST_PATH_BYTES 512
#define BUSTER_EXECUTABLE_TEST_MAX_BOUNDARIES 4096

extern const uint32_t executable_test_lane_counts[4];

typedef struct ExecutableTestTally ExecutableTestTally;
struct ExecutableTestTally
{
    const char* check;
    uint64_t checked;
    uint64_t failures;
};
void executable_test_expect(ExecutableTestTally* tally, bool condition, const char* what, uint64_t index);
bool executable_test_report(const ExecutableTestTally* tally);

// ---------------------------------------------------------------------------------------------------------------------
// Running and reading files

// The test directory, and paths in it.
typedef struct ExecutableTestDirectory ExecutableTestDirectory;
struct ExecutableTestDirectory
{
    uint64_t id_order;
    char path[BUSTER_EXECUTABLE_TEST_PATH_BYTES];
    bool keep;
};

bool executable_test_run_arguments(char** arguments, char** environment, uint8_t* output, uint64_t* output_length, int* status);

bool executable_test_runs(const char* path, const uint8_t* expected, uint64_t expected_length);

const char* executable_test_fixture_path(const ExecutableTestDirectory* directory, const char* path, char* copy);

bool executable_test_runs_fixture(const ExecutableTestDirectory* directory, const char* path, const uint8_t* expected, uint64_t expected_length);

String8 executable_test_read(Arena* arena, const char* path);
// ---------------------------------------------------------------------------------------------------------------------
// Writing with lanes

typedef struct ExecutableTestWrite ExecutableTestWrite;
struct ExecutableTestWrite
{
    Link* link;
    ExecutableOptions options;
    ExecutableResult result;
    // With `starve`, lane `starved_lane` leaves executable_write only `room` bytes of its scratch arena.
    bool starve;
    uint32_t starved_lane;
    uint64_t room;
    bool succeeded;
};
void executable_test_lane_main(void* argument);

bool executable_test_write(Link* link, SymbolId entry, String8 path, uint32_t lanes, ExecutableResult* result, uint64_t* boundaries, uint64_t boundary_capacity);

bool executable_test_reset(Link* link, const char* path);

uint8_t* executable_test_save(const Link* link, Arena* arena);
void executable_test_restore(Link* link, const uint8_t* saved);

void executable_test_print_failure(const char* what, const ExecutableResult* result);
// ---------------------------------------------------------------------------------------------------------------------
// Fields and headers
//
// What the file says about its own layout, read back from its headers: the program headers' segments and the section
// headers' sections, by name.

typedef struct ExecutableTestImage ExecutableTestImage;
struct ExecutableTestImage
{
    const Elf64_Ehdr* header;
    const Elf64_Phdr* program_headers;
    const Elf64_Shdr* section_headers;
    const char* names;
    bool valid;
};

ExecutableTestImage executable_test_image_of(String8 file, uint16_t type);
ExecutableTestImage executable_test_image(String8 file);

const Elf64_Shdr* executable_test_section(const ExecutableTestImage* image, const char* name);

const Elf64_Phdr* executable_test_segment(const ExecutableTestImage* image, uint32_t type);

// ---------------------------------------------------------------------------------------------------------------------
// Unwind tables, read back
//
// A file's .eh_frame_hdr read as an unwinder reads it, against the test's own walk of .eh_frame (executable_test_unwind),
// which test-dynamic's checks of its PIEs share.

// An FDE that the test's walk of .eh_frame finds: its address, and the initial location and range that its pc_begin and
// pc_range give.
typedef struct ExecutableTestFde ExecutableTestFde;
struct ExecutableTestFde
{
    uint64_t address;
    int64_t initial;
    uint64_t range;
};

uint64_t executable_test_walk_frames(const uint8_t* bytes, uint64_t size, uint64_t address, uint64_t* cies, ExecutableTestFde* fdes, uint64_t capacity);

uint64_t executable_test_lookup(const uint8_t* table, uint64_t count, uint64_t header, int64_t pc);

uint64_t executable_test_fde_at(const ExecutableTestFde* fdes, uint64_t count, uint64_t address);

const char* executable_test_unwind(const Link* link, String8 file, uint64_t base, uint32_t units, const ExecutableResult* result);

bool executable_test_build_id(Arena* arena, String8 file, const uint64_t* boundaries, uint64_t chunks);

typedef struct ExecutableTestLink ExecutableTestLink;
struct ExecutableTestLink
{
    Link link;
    Arena tables;
    Arena names;
    Arena bytes;
};

bool executable_test_link_begin(ExecutableTestLink* test, uint64_t bytes);
void executable_test_link_end(ExecutableTestLink* test);

pid_t executable_test_read_fifo(const char* fifo, int input, const char* copy);

bool executable_test_succeeded(pid_t child);

bool executable_test_find_sym(const ExecutableTestImage* image, String8 file, const char* table_name, const char* name, Elf64_Sym* out);

int run_executable_tests(int argc, char** argv);
