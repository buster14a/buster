// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of corpus_debug.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <tests/linker/corpus_compare.h>
#include <tests/linker/corpus_contents.h>

// Structures of later modules, of which this one only has pointers.
typedef struct DynamicTestImage DynamicTestImage;

#define BUSTER_FOREIGN_CORPUS_DEBUG_SECTIONS 64

// A unit or a set of an output's section: by its size, or by the unit that it refers to.
typedef struct ForeignCorpusDebugUnit ForeignCorpusDebugUnit;
struct ForeignCorpusDebugUnit
{
    uint64_t key;
    uint64_t place;
};

typedef struct ForeignCorpusDebugSpan ForeignCorpusDebugSpan;
struct ForeignCorpusDebugSpan
{
    uint64_t begin;
    uint64_t end;
};

typedef struct ForeignCorpusDebugSection ForeignCorpusDebugSection;
struct ForeignCorpusDebugSection
{
    const char* name;
    const uint8_t* bytes;
    uint64_t size;
    ForeignCorpusDebugUnit* units;
    uint64_t unit_count;
    uint8_t* taken; // the units that are an object's already, where they are looked for by their sizes
    bool leads;     // whether those of every object are, or only those of objects without a .debug_info
    bool merged;    // of strings that the inputs have in a section to be merged
    ForeignCorpusDebugSpan* spans; // of the parts that are found
    uint64_t span_count;
    uint64_t span_capacity;
};

typedef struct ForeignCorpusDebugFile ForeignCorpusDebugFile;
struct ForeignCorpusDebugFile
{
    char* path;
    bool there;
};

typedef struct ForeignCorpusDebug ForeignCorpusDebug;
struct ForeignCorpusDebug
{
    ForeignCorpusDebugSection sections[BUSTER_FOREIGN_CORPUS_DEBUG_SECTIONS];
    uint32_t section_count;
    // Whether the output has more debug sections than that.
    bool full;
    // The files whose debug information isn't there, none of which has anything else in the output.
    uint64_t absent;
    // Which sections of the object that is looked at were compressed, by their numbers, or 0 for none.
    const uint8_t* packed;
    // The files whose debug information is or should be there: --trace doesn't say which of an archive's members of one name is
    // loaded, so that one of them is there is enough.
    ForeignCorpusDebugFile* files;
    uint64_t file_count;
    uint64_t file_capacity;
    // The lists, which grow while the arena of the checks is popped.
    Arena arena;
};

// An object's file with its compressed sections decompressed.
typedef struct ForeignCorpusUnpacked ForeignCorpusUnpacked;
struct ForeignCorpusUnpacked
{
    // The file itself if it has none that can be. Those that can't keep SHF_COMPRESSED.
    String8 file;
    // Which sections were, by their numbers, or 0 for none.
    const uint8_t* packed;
};

ForeignCorpusUnpacked foreign_corpus_unpack(String8 file, Arena* arena);

uint64_t foreign_corpus_debug_unit_size(const uint8_t* bytes, uint64_t size, uint64_t place);

ForeignCorpusDebug foreign_corpus_debug(const DynamicTestImage* image);

void foreign_corpus_check_debug(const ForeignCorpusOutput* output, ForeignCorpusDebug* debug, const ForeignCorpusObject* object, const char* path, bool live, const ForeignCorpusTarget* targets,
                                       ForeignCorpusCoverage* coverage, bool quiet, Arena* arena);

void foreign_corpus_check_debug_rest(ForeignCorpusDebug* debug, ForeignCorpusCoverage* coverage, bool quiet);
