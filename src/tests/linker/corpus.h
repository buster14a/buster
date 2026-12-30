// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of corpus.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <buster/linker/runtime.h>
#include <tests/linker/resolve.h>

// The kinds of output the corpus links (link-foreign's -pie, -static, -static -pie and -shared).
typedef enum ForeignCorpusKind
{
    FOREIGN_CORPUS_PIE,
    FOREIGN_CORPUS_STATIC,
    FOREIGN_CORPUS_STATIC_PIE,
    FOREIGN_CORPUS_SHARED,
    FOREIGN_CORPUS_KINDS,
} ForeignCorpusKind;

bool foreign_corpus_synthesized(const char* name);

enum
{
    FOREIGN_CORPUS_NOTICED = 16,
};

// The parts of an operation that the contents check's planted faults change (foreign_corpus_planted_contents).
typedef enum ForeignCorpusPart
{
    FOREIGN_CORPUS_PART_REGISTER,
    FOREIGN_CORPUS_PART_CALL,
    FOREIGN_CORPUS_PART_BEFORE,
    FOREIGN_CORPUS_PART_RELATIVE,
    FOREIGN_CORPUS_PART_SYMBOLIC,
    FOREIGN_CORPUS_PARTS,
} ForeignCorpusPart;

typedef struct ForeignCorpus ForeignCorpus;
struct ForeignCorpus
{
    char directory[BUSTER_FOREIGN_TEST_PATH_BYTES];
    const char* self;
    const char* compilers[4];
    uint32_t compiler_count;
    const char* linkers[4];
    uint32_t linker_count;
    ForeignTestSystem system;
    // Each kind's crt objects, by RuntimeObject, as GCC's driver gives them (empty for none): the PIE's are
    // runtime.c's, and the others beside them, as GCC installs them (crt1.o and rcrt1.o beside Scrt1.o, crtbeginT.o and
    // crtend.o beside crtbeginS.o).
    char objects[FOREIGN_CORPUS_KINDS][RUNTIME_OBJECTS][BUSTER_FOREIGN_TEST_PATH_BYTES];
    ForeignTestTally tally;
    // By the kind of field, in how many programs a wrong value in a skipped one showed (foreign_corpus_planted_skips).
    uint32_t noticed[FOREIGN_CORPUS_NOTICED];
    // How many outputs had a line table that stands alone (foreign_corpus_planted_contents).
    uint32_t tables;
    // Which whole debug sections some output had to be left out or changed, a bit each (foreign_corpus_planted_debug).
    uint32_t debug_cases;
    // How many sets of .debug_aranges were cut (foreign_corpus_planted_sets).
    uint32_t cut_sets;
    // In how many outputs a definition's name and an import's were changed (foreign_corpus_planted_names).
    uint32_t names[2];
    // How many outputs had each of these parts to change.
    uint32_t parts[FOREIGN_CORPUS_PARTS];
    uint32_t jobs;
    Arena* arena;
};

int run_foreign_corpus_tests(int argc, char** argv);
