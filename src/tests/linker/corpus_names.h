// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What other tests use of corpus_names.c.
#pragma once

#include <buster/string.h>
#include <tests/linker/corpus.h>
#include <tests/linker/corpus_compare.h>

// Structures of later modules, of which this one only has pointers.
typedef struct DynamicTestImage DynamicTestImage;

void foreign_corpus_expect_names(ForeignCorpus* corpus, const DynamicTestImage* image, const ForeignCorpusLoaded* loaded, const char* linker, const char* detail);

void foreign_corpus_planted_names(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const char* detail);
