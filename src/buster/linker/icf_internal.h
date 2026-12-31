// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the files of `icf` share, and what its tests look at.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <buster/linker/gc.h>
#include <buster/linker/icf.h>

#define BUSTER_FOREIGN_ICF_BUCKETS 256

typedef struct ForeignIcfLane ForeignIcfLane;
struct ForeignIcfLane
{
    uint32_t offsets[BUSTER_FOREIGN_ICF_BUCKETS];
    bool changed;
};

typedef struct ForeignIcfBucket ForeignIcfBucket;
struct ForeignIcfBucket
{
    uint32_t begin;
    uint32_t count;
};

typedef struct ForeignIcf ForeignIcf;
struct ForeignIcf
{
    const ForeignGcLinkState* gc;
    const ForeignLink* input;
    ForeignIcfLane* lanes;
    ForeignIcfBucket buckets[BUSTER_FOREIGN_ICF_BUCKETS];
    // Zero for an ineligible atom. While grouping, only the previous group is visible to a relocation.
    AtomId* group;
    AtomId* next;
    AtomId* targets;
    String8** versions;
    uint64_t* hashes;
    AtomId* order;
    AtomId* slots;
    uint8_t* multiple;
};

ForeignLinkResult foreign_icf_keep_all(ForeignGcLinkState* state, Arena* arena);

bool foreign_icf_split(ForeignIcf* icf, ForeignIcfBucket bucket, bool first);

ForeignLinkResult foreign_icf_fold(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, ForeignLink* moved, ForeignIcfOptions options, Arena* arena);

ForeignLinkResult foreign_gc_link(ForeignLink* output, const Foreign* foreign, const ForeignLink* input,
                                                                const ForeignGcRoots* roots, Arena* arena, Arena* name_arena);
