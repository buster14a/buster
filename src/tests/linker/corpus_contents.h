// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of corpus_contents.c.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <tests/linker/corpus.h>
#include <tests/linker/corpus_compare.h>

// Structures of later modules, of which this one only has pointers.
typedef struct DynamicTestImage DynamicTestImage;
typedef struct ForeignCorpusOutput ForeignCorpusOutput;

//
// A look at an output's contents for test-foreign-corpus (tests/linker/corpus.c includes this file): whether the relocated
// fields hold what they should, for a part of them. It is a sample that catches wrong fields, not a second linker.
//
// It reads the input files that the link loaded, with a reader of its own (foreign_corpus_object), and takes the sections
// whose place in the output is sure: those that define a strong global function or object, outside COMDAT groups, whose name
// is once in the output's symbol table. There it checks:
//   - that every byte outside the relocated fields, and the instructions that a linker may rewrite with them, is the
//     input's;
//   - direct fields: a relative or an absolute one reaches its symbol, or the symbol's PLT stub;
//   - addresses of 64 bits: in place, or by the dynamic relocation there, whose type has to write that address;
//   - loads and calls through the GOT: the slot is the symbol's, or the instruction was rewritten to reach the symbol, in
//     one of the ways that keep its meaning (foreign_corpus_rewrite).
// It skips, and counts by reason, thread-local fields, those to sections whose place isn't sure (merged strings and
// constants among them), and those to names that are more than once in the output or have no definition there.

typedef enum ForeignCorpusField
{
    FOREIGN_CORPUS_FIELD_DIRECT,
    FOREIGN_CORPUS_FIELD_ADDRESS,
    FOREIGN_CORPUS_FIELD_SLOT,
    FOREIGN_CORPUS_FIELD_REWRITTEN,
    // In debug sections (tests/linker/corpus_debug.c): addresses, offsets into other debug sections, and into strings.
    FOREIGN_CORPUS_FIELD_DEBUG_ADDRESS,
    FOREIGN_CORPUS_FIELD_DEBUG_PLACE,
    FOREIGN_CORPUS_FIELD_DEBUG_STRING,
    FOREIGN_CORPUS_FIELDS,
    FOREIGN_CORPUS_FIELD_THREAD = FOREIGN_CORPUS_FIELDS,
    FOREIGN_CORPUS_FIELD_PLACELESS,
    FOREIGN_CORPUS_FIELD_NAME,
    FOREIGN_CORPUS_FIELD_OTHER,
    FOREIGN_CORPUS_FIELD_DEBUG_SKIPPED,
    FOREIGN_CORPUS_FIELD_KINDS,
} ForeignCorpusField;

extern const char* const foreign_corpus_field_names[FOREIGN_CORPUS_FIELD_KINDS];

enum
{
    FOREIGN_CORPUS_SKIPPED = 64,
};

// What a linker made of an instruction that uses a GOT slot, by the bytes before its field: nothing, or one that does the same
// without the slot.
typedef enum ForeignCorpusRewrite
{
    FOREIGN_CORPUS_REWRITE_NONE,
    // lea of the target, a call of it, or a jump there: the field is relative.
    FOREIGN_CORPUS_REWRITE_LEA,
    FOREIGN_CORPUS_REWRITE_CALL,
    FOREIGN_CORPUS_REWRITE_JUMP,
    // The target's address as the instruction's constant of 32 bits, extended with its sign or with zeros.
    FOREIGN_CORPUS_REWRITE_SIGNED,
    FOREIGN_CORPUS_REWRITE_UNSIGNED,
    // Another instruction: another register, operation or width.
    FOREIGN_CORPUS_REWRITE_WRONG,
    FOREIGN_CORPUS_REWRITES,
} ForeignCorpusRewrite;

typedef struct ForeignCorpusCoverage ForeignCorpusCoverage;
struct ForeignCorpusCoverage
{
    uint64_t sections;
    uint64_t checked_sections;
    // The fields of all loaded sections, and by kind those of the checked ones: checked for the first kinds, skipped for
    // the others.
    uint64_t fields;
    uint64_t kinds[FOREIGN_CORPUS_FIELD_KINDS];
    uint64_t wrong;
    uint64_t debug_parts;
    uint64_t debug_fields;
    // The debug sections among those that the inputs have compressed, and the ones that can't be decompressed, which are wrong.
    uint64_t unpacked_parts;
    uint64_t packed;
    // Where the file has the value of the first field checked of each kind, for the planted faults, 0 for none.
    uint64_t first[FOREIGN_CORPUS_FIELDS];
    // And that of the first one of each kind in a debug section that an input has compressed.
    uint64_t unpacked_first[FOREIGN_CORPUS_FIELDS];
    // Where the file has the first fields of each skipped kind, whose faults the programs themselves have to notice.
    uint64_t skipped[FOREIGN_CORPUS_FIELD_KINDS][FOREIGN_CORPUS_SKIPPED];
    // Where the file has the first line table that stands alone, of an object without a .debug_info, 0 for none.
    uint64_t table;
    // And the first field behind an instruction rewritten in each way, and r_info of the first dynamic relocation that a checked
    // address or slot needs, without a symbol and with one.
    uint64_t rewritten[FOREIGN_CORPUS_REWRITES];
    uint64_t typed[2];
};

// A dynamic relocation of an output, by the place that it writes: its type and symbol, its addend, and where the file has
// that and r_info, 0 for one of .relr.dyn, which has none.
typedef struct ForeignCorpusPlaced ForeignCorpusPlaced;
struct ForeignCorpusPlaced
{
    uint64_t place;
    uint64_t addend;
    uint64_t file;
    uint64_t info;
    uint32_t type;
    uint32_t symbol;
};

// What the checks need of an output: its symbols by their names' hashes, with the first key of each value of the hashes'
// top bits, and its dynamic relocations by place.
struct ForeignCorpusOutput
{
    const DynamicTestImage* image;
    ForeignCorpusTable symbols;
    ForeignCorpusTable dynamic;
    ForeignCorpusKey* keys;
    uint64_t key_count;
    uint64_t* starts;
    uint32_t shift;
    ForeignCorpusPlaced* placed;
    uint64_t placed_count;
    // The names that the link wraps, and whether the linker redirects an object's references to its own definitions too, as
    // lld does and GNU ld, mold and link-foreign don't.
    char* const* wraps;
    uint32_t wrap_count;
    bool wraps_defined;
    // What of the debug sections the link leaves out (ForeignCorpusLoaded).
    bool drops_debug;
    bool indexes_debug;
    bool ready;
};

ForeignCorpusOutput foreign_corpus_output(const DynamicTestImage* image, Arena* arena);

uint64_t foreign_corpus_count(const ForeignCorpusOutput* output, const char* name);

const ForeignCorpusPlaced* foreign_corpus_placed_at(const ForeignCorpusOutput* output, uint64_t place);

// What a field's symbol is in the output: its name for one that the loader binds by it, and its address if that is sure.
typedef struct ForeignCorpusTarget ForeignCorpusTarget;
struct ForeignCorpusTarget
{
    const char* name;
    uint64_t address;
    bool known;
    // Whether its address is a number, which doesn't move with the output.
    bool fixed;
    // Why a field to it is skipped, or FOREIGN_CORPUS_FIELDS for one that is checked.
    ForeignCorpusField skipped;
};

const char* foreign_corpus_reference(const ForeignCorpusOutput* output, const char* name, Arena* arena);

const ForeignCorpusOutput* foreign_corpus_indexed(const DynamicTestImage* image, Arena* arena);

bool foreign_corpus_has_second_name(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, uint64_t first, uint64_t second);

bool foreign_corpus_has_bytes(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, String8 file, uint64_t symbol);

bool foreign_corpus_has_reference(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, String8 file, uint64_t section, const ForeignCorpusRela* entry, uint64_t defined);

ForeignCorpusCoverage foreign_corpus_expect_contents(ForeignCorpus* corpus, const DynamicTestImage* image, const ForeignCorpusLoaded* loaded, const char* linker, const char* detail);

void foreign_corpus_rewrite_test(ForeignCorpus* corpus);

void foreign_corpus_planted_contents(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const ForeignCorpusCoverage* coverage, uint32_t needed,
                                            uint32_t needed_unpacked, const char* detail);

#define BUSTER_FOREIGN_CORPUS_DEBUG_CASES 6

void foreign_corpus_planted_sets(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const char* detail);

void foreign_corpus_lone_sections(ForeignCorpus* corpus);

void foreign_corpus_planted_debug(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const char* detail);

void foreign_corpus_planted_packed(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const char* base, const char* detail);
