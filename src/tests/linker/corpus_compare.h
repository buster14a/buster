// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of corpus_compare.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <tests/linker/corpus.h>
#include <elf.h>

// Structures of later modules, of which this one only has pointers.
typedef struct DynamicTestImage DynamicTestImage;

typedef struct ForeignCorpusKey ForeignCorpusKey;
struct ForeignCorpusKey
{
    uint64_t hash;
    uint64_t row;
};

uint64_t foreign_corpus_mix(uint64_t hash, uint64_t value);

uint64_t foreign_corpus_name_hash(const char* name);

void foreign_corpus_sort_keys(ForeignCorpusKey* keys, ForeignCorpusKey* scratch, uint64_t count, uint64_t* counts);

// A symbol table of an image with its strings.
typedef struct ForeignCorpusTable ForeignCorpusTable;
struct ForeignCorpusTable
{
    const Elf64_Sym* symbols;
    uint64_t count;
    const Elf64_Shdr* strings;
};

ForeignCorpusTable foreign_corpus_table(const DynamicTestImage* image, const char* name);

const char* foreign_corpus_symbol_name(const DynamicTestImage* image, const ForeignCorpusTable* table, uint64_t index);

DynamicTestImage foreign_corpus_image(String8 file);

// A version by its index in .gnu.version: its name, and the library that a needed one comes from ("" for one of the
// output's own).
typedef struct ForeignCorpusVersion ForeignCorpusVersion;
struct ForeignCorpusVersion
{
    const char* name;
    const char* library;
};

// An image's versions, from .gnu.version_r and .gnu.version_d, by index (none for the indices without one).
typedef struct ForeignCorpusVersions ForeignCorpusVersions;
struct ForeignCorpusVersions
{
    const Elf64_Half* indices;
    uint64_t index_count;
    ForeignCorpusVersion* versions;
    uint32_t count;
};

ForeignCorpusVersions foreign_corpus_versions(const DynamicTestImage* image, Arena* arena);

// The sections of the dynamic relocations the comparison reads: a static executable's IRELATIVE ones are in .rela.iplt
// (link-foreign's, as GNU ld's) or .rela.plt.
extern const char* const foreign_corpus_relocation_sections[3];

int foreign_corpus_compare_addresses(const void* a, const void* b);

const Elf64_Shdr* foreign_corpus_section_at(const DynamicTestImage* image, uint64_t address);

bool foreign_corpus_in_got(const DynamicTestImage* image, uint64_t address);

uint64_t foreign_corpus_relative(const DynamicTestImage* image, uint64_t* entries);

// An archive's members lie at even offsets, so an object's records are read through types that take any place.
typedef Elf64_Shdr ForeignCorpusSection __attribute__((aligned(1)));
typedef Elf64_Sym ForeignCorpusSymbol __attribute__((aligned(1)));
typedef Elf64_Rela ForeignCorpusRela __attribute__((aligned(1)));
typedef Elf64_Word ForeignCorpusWord __attribute__((aligned(1)));

// An object file's sections and symbols, for what the comparison reads of the inputs, apart from the linker's own reader.
typedef struct ForeignCorpusObject ForeignCorpusObject;
struct ForeignCorpusObject
{
    String8 file;
    const ForeignCorpusSection* sections;
    uint64_t section_count;
    const char* section_names;
    uint64_t section_names_size;
    const ForeignCorpusSymbol* symbols;
    uint64_t symbol_count;
    uint64_t first_global;
    const char* names;
    uint64_t names_size;
    const ForeignCorpusWord* extended;
    uint64_t extended_count;
};

bool foreign_corpus_inside(String8 file, const ForeignCorpusSection* section);

ForeignCorpusObject foreign_corpus_object(String8 file);

const char* foreign_corpus_object_name(const ForeignCorpusObject* object, uint64_t symbol);

const char* foreign_corpus_section_name(const ForeignCorpusObject* object, uint64_t section);

uint64_t foreign_corpus_object_section(const ForeignCorpusObject* object, uint64_t symbol);

String8 foreign_corpus_map(const char* path);

void foreign_corpus_unmap(String8 file);

const char* foreign_corpus_base_name(const char* path);

// The files that one linker loaded, from its --trace: a line "path" or "archive(member)" each, with the path resolved and
// the member's file name alone, in order. And of the line: the names that it wraps (--wrap), which change what an undefined
// name refers to (foreign_corpus_reference), whether it collects garbage (--gc-sections), whether it leaves out debug sections (-S), and
// whether an index takes the place of the sections with the names for a debugger (--gdb-index).
typedef struct ForeignCorpusLoaded ForeignCorpusLoaded;
struct ForeignCorpusLoaded
{
    char** files;
    uint64_t count;
    // Files that it may have loaded beside those, or null: nothing of them is in the output but imports that they refer to.
    char** opened;
    uint64_t opened_count;
    char** wraps;
    uint32_t wrap_count;
    bool wraps_defined;
    bool collects;
    bool drops_debug;
    bool indexes_debug;
};

ForeignCorpusLoaded foreign_corpus_loaded(const char* log, const char* directory, Arena* arena);

void foreign_corpus_each_file(const ForeignCorpusLoaded* loaded, void (*each)(void* context, String8 file, const char* path), void* context);

// Hashes in a table of their own, in order once they are sorted.
typedef struct ForeignCorpusHashes ForeignCorpusHashes;
struct ForeignCorpusHashes
{
    uint64_t* values;
    uint64_t count;
    uint64_t capacity;
};

void foreign_corpus_hashes_add(ForeignCorpusHashes* hashes, uint64_t hash);

// The COMDAT groups that several loaded files have, any of whose copies a linker may keep, and the names that these copies
// refer to and the local ones that they define: the copies may refer to one function each in its way, by its name or by its
// section, and only a reference by name may need a GOT slot; and a compiler gives a copy its own local parts
// (f.isra.0, f.constprop.0) as it sees fit in that file. And the local names in mergeable sections, whose pieces garbage
// collection may drop one by one, where a hidden name counts as local too, and those of functions' tables for unwinding (.gcc_except_table.FUNCTION), each with its
// function's name at the same place in `owners`, until foreign_corpus_copies keeps those whose function we don't have. And every
// definition of the files, by its name, type and size, which a symbol that only one linker's garbage collection keeps has to be.
typedef struct ForeignCorpusCopies ForeignCorpusCopies;
struct ForeignCorpusCopies
{
    ForeignCorpusHashes groups;
    // The definitions that several files have a copy of, by a COMDAT group's signature or a weak name, and how many files do.
    ForeignCorpusHashes twins;
    ForeignCorpusHashes twin_counts;
    ForeignCorpusHashes names;
    ForeignCorpusHashes locals;
    ForeignCorpusHashes merged;
    ForeignCorpusHashes tables;
    ForeignCorpusHashes owners;
    ForeignCorpusHashes defined;
    bool naming;
    bool read;
};

uint64_t foreign_corpus_group(const ForeignCorpusObject* object, String8 file, uint64_t at);

void foreign_corpus_hashes_sort(ForeignCorpusHashes* hashes);

bool foreign_corpus_is_among(const uint64_t* hashes, uint64_t count, uint64_t hash);

bool foreign_corpus_defines_version(const ForeignCorpusVersions* versions, const char* name);

void foreign_corpus_planted(ForeignCorpus* corpus, String8 file, const char* detail);

void foreign_corpus_planted_collection(ForeignCorpus* corpus);

void foreign_corpus_compare(ForeignCorpus* corpus, const DynamicTestImage* ours, const ForeignCorpusLoaded* our_files, String8 file,
                                   const ForeignCorpusLoaded* their_files, const char* linker, const char* detail);
