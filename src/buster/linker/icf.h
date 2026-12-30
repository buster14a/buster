// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Folds identical sections, between marking and compaction.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <buster/linker/gc.h>

typedef struct ForeignIcfOptions ForeignIcfOptions;
struct ForeignIcfOptions
{
    uint32_t lanes;
    bool keep_all;
    bool print;
};

void foreign_icf_lane(void* argument);

ForeignLinkResult foreign_gc_link_compact(ForeignLink* output, const Foreign* foreign, const ForeignLink* input,
                                                const ForeignGcRoots* roots, Arena* arena, Arena* name_arena, ForeignIcfOptions icf);
