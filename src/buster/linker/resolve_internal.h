// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `resolve` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/import.h>
#include <buster/linker/resolve.h>
#include <sys/stat.h>

#define BUSTER_FOREIGN_INPUT_WHOLE_ARCHIVE 0x02
#define BUSTER_FOREIGN_INPUT_AS_NEEDED 0x04
#define BUSTER_FOREIGN_INPUT_STATIC 0x08

#define BUSTER_FOREIGN_SECTION_COMMON (BUSTER_FOREIGN_SECTION_RESERVED | SHN_COMMON)

#define BUSTER_FOREIGN_NAME_REFERENCED 0x01

// Resolves `command` on a group of `lanes` lanes (pinned to `cpus`, if given), by `path`: fills `foreign`, whose arena
// it reserves. Returns the first failure by position (also foreign->failure); release `foreign` either way. It is
// foreign_begin and foreign_run_lanes, between which a caller may open the first inputs (foreign_open_first).
ForeignFailure foreign_run(Foreign* foreign, const ForeignCommand* command, uint32_t lanes, const uint32_t* cpus);

#define BUSTER_FOREIGN_NO_POSITION UINT64_MAX

#define BUSTER_FOREIGN_PATH_BYTES 4096

bool foreign_join(char* path, String8 directory, const char* prefix, String8 name, const char* suffix);

String8 foreign_directory(String8 path);

bool foreign_script_join(char* path, String8 script, String8 name);

bool foreign_beside(char* path, String8 file, String8 name);

String8 foreign_map(const char* path, int* error, struct stat* status);

// ---------------------------------------------------------------------------------------------------------------------
// The parse (step 2)
//
// A round's objects are parsed in two phases, which count, place and fill (rule 3):
//   - Headers, split across the lanes by object: an archive member's header first (import_archive_member; a thin
//     archive's member is then mapped from its file), then the ELF header and section table (import_elf: every
//     section within the file, the names' table), the symbol table (import_symbols) and its first global symbol
//     (sh_info), each relocation section's header (linked to the symbol table, for a section of the object, at most one
//     per section) and how many COMDAT groups there are. The vector path checks eight section headers at a time,
//     transposed (link_transpose_words), and lists the symbol tables, extended indices and relocation sections by
//     compression; anything out of the ordinary sends the object to the exact path, which says what is wrong and
//     where.
//   - Then every lane places the round's objects' global symbols and groups by prefix sums of their counts, lane 0
//     pushes the round's columns, and the symbols are filled split across the lanes by symbol, across objects'
//     boundaries: each one's name, its length and link_hash, value, size, section index, st_info and st_other. The
//     vector path reads eight symbols at a time (import_load_records3), checks them in masks, finds each name's NUL with
//     a masked 64-byte load and hashes eight names at a time (link_hash_rows); a batch with anything out of the
//     ordinary is the exact path's, a symbol at a time. Each object's groups are read by import_object_groups, by the
//     lane that read its headers: an object has few, so both paths read them a group at a time.

// GNU's binding for a symbol unique in the process (STB_GNU_UNIQUE), which g++ gives inline functions' static
// variables, in COMDAT groups.
#define BUSTER_FOREIGN_UNIQUE STB_GNU_UNIQUE

bool foreign_headers_vector(ForeignObject* object, Arena* arena, ImportResult* failure);

bool foreign_symbols_vector(Foreign* foreign, ForeignObject* object, uint32_t first, uint32_t count, uint32_t at, ForeignSymbols* symbols, ForeignLane* lane,
                                   ImportResult* failure);

void foreign_object_groups(Foreign* foreign, ForeignRound* round, uint32_t id, ForeignLane* lane);

// The most a compressed section adds to its object's weight: DWARF32's reach, past which the link refuses it.
#define BUSTER_FOREIGN_WEIGHT_SECTION_BYTES (1ull << 32)
// The archives' symbol indexes, for the choice of the lanes (docs/foreign-driver.md, "The default lanes"): from how many bytes
// of them on they count, all of a link's together, and what a byte counts then, in bytes of objects. The least pays for all
// lanes at once: a link that loads little of its archives is slower on a few lanes than on one.
#define BUSTER_FOREIGN_INDEX_LEAST (5ull << 20)

uint64_t foreign_object_weight(String8 bytes);

uint64_t foreign_archive_weight(const ForeignInput* input, uint64_t* indexes);

uint64_t foreign_index_weight(uint64_t indexes);

bool foreign_name_order(ForeignNames* names, Arena* arena);
