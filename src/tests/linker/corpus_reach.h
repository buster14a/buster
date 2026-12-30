// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of corpus_reach.c.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <tests/linker/corpus_compare.h>

// Structures of later modules, of which this one only has pointers.
typedef struct DynamicTestImage DynamicTestImage;

// A row's answer: how many steps its chain has, 1 for a definition that a copy itself refers to or has, or 0 for none. And whether it
// ends at a group that is kept as a whole.
typedef struct ForeignCorpusChain ForeignCorpusChain;
struct ForeignCorpusChain
{
    uint32_t step;
    bool whole;
    // The output has the definition's bytes where it has its name.
    bool placed;
};

void foreign_corpus_reached(const ForeignCorpusCopies* copies, const ForeignCorpusLoaded* loaded, const DynamicTestImage* image, bool whole_groups, const uint64_t* rows,
                                   ForeignCorpusChain* chains, uint32_t count, const uint64_t* alone, uint64_t alone_count, Arena* arena);
