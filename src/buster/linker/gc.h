// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Drops sections that nothing reaches.
#pragma once

#include <buster/base.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/resolve.h>
#include <buster/linker/unwind.h>
#include <buster/linker/converted.h>
#include <buster/linker/convert.h>

typedef enum ForeignGcError
{
    FOREIGN_GC_ERROR_NONE,
    FOREIGN_GC_ERROR_INPUT,
    FOREIGN_GC_ERROR_MEMORY,
    FOREIGN_GC_ERROR_UNWIND,
} ForeignGcError;

typedef struct ForeignGcRoots ForeignGcRoots;
struct ForeignGcRoots
{
    // Zero is allowed when the link has no entry (for example a shared library).
    SymbolId entry;
    // The caller's export policy and -u/--undefined roots, not every global definition automatically.
    const SymbolId* exports;
    uint32_t export_count;
    const AtomId* retained;
    uint32_t retained_count;
};

typedef struct ForeignGc ForeignGc;
struct ForeignGc
{
    AtomId* atoms;
    SymbolId* symbols;
    FixupId* fixups;
    LinkCapacity kept;
    uint32_t rounds;
};

// Optional non-relocation dependencies, such as code -> FDE -> CIE. offsets has atoms.count + 1 entries, starts at
// zero and ends at count; targets has count entries. These borrowed columns are immutable and need no padding.
// They contribute atom liveness without manufacturing fixups or symbols. Null means no extra dependencies.
typedef struct ForeignGcEdges ForeignGcEdges;
struct ForeignGcEdges
{
    const uint32_t* offsets;
    const AtomId* targets;
    uint32_t count;
};

ForeignGcError foreign_gc_mark_edges(const Link* link, const ForeignGcRoots* roots, const ForeignGcEdges* edges,
                                                                  Arena* arena, ForeignGc* output);

typedef struct ForeignGcFrame ForeignGcFrame;
struct ForeignGcFrame
{
    uint32_t object;
    uint32_t section;
    AtomId atom;
    AtomId first_node;
    ForeignUnwindInput source;
    // Original-object coordinates, from COMDAT pruning when already present, otherwise parsed here.
    const ForeignUnwind* original;
    ForeignUnwind parsed;
    // Current input Link coordinates; index maps these records back to original->records.
    ForeignUnwind current;
    uint32_t* index;
    // The final plan is allocated in the output arena and keeps original-object coordinates.
    ForeignLinkUnwind* final;
};

// The atoms that an R_X86_64_NONE of `holder` keeps.
typedef struct ForeignGcHolds ForeignGcHolds;
struct ForeignGcHolds
{
    AtomId* holder;
    AtomId* held;
    uint32_t count;
};

typedef struct ForeignGcLinkState ForeignGcLinkState;
struct ForeignGcLinkState
{
    ForeignGcFrame** frames;
    bool needs_unwind_graph;
    ForeignGcRoots roots;
    ForeignGcEdges edges;
    // The SHF_LINK_ORDER pairs (foreign_link_orders): each dependent and its linked atom are one another's edges.
    ForeignLinkOrders orders;
    ForeignGcHolds holds;
    Link graph;
    ForeignGc marked;
    AtomId* atoms;
    SymbolId* symbols;
    uint64_t* values;
    uint64_t* sizes;
    LinkCapacity capacity;
};

ForeignLinkResult foreign_gc_link_failure(ForeignLinkError error, uint32_t object, uint32_t section);

ForeignLinkResult foreign_gc_link_roots(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, const ForeignGcRoots* roots, Arena* arena);

ForeignLinkResult foreign_gc_link_frames(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, Arena* arena);

bool foreign_gc_link_has_group_edges(const Foreign* foreign, const ForeignLink* input);

ForeignLinkResult foreign_gc_link_holds(ForeignGcHolds* holds, const Foreign* foreign, const ForeignLink* input, Arena* arena);

ForeignLinkResult foreign_gc_link_graph(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, Arena* arena);

ForeignLinkResult foreign_gc_link_plans(ForeignGcLinkState* state, const ForeignLink* input, Arena* arena, Arena* scratch);

ForeignLinkResult foreign_gc_link_maps(ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, Arena* arena);

ForeignLinkResult foreign_gc_link_copy(ForeignLink* output, const ForeignGcLinkState* state, const ForeignLink* input, Arena* arena, Arena* name_arena);

ForeignLinkResult foreign_gc_link_external(ForeignLink* output, const ForeignGcLinkState* state, const Foreign* foreign, const ForeignLink* input, Arena* arena, bool folded);

ForeignLinkResult foreign_gc_link_finish_copies(ForeignLink* output, const Foreign* foreign, Arena* arena);
