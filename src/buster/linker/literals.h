// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Merges strings and constants.
#pragma once

#include <buster/base.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/write.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <buster/linker/debug.h>
#include <x86intrin.h>

// The pools: one for each kind of entry and each alignment to a page's. The kinds are strings of characters of 1, 2 and 4
// bytes, and constants of 2 to 64.
#define BUSTER_FOREIGN_LITERAL_ALIGNMENTS 13

#define BUSTER_FOREIGN_LITERAL_KINDS 9
#define BUSTER_FOREIGN_LITERAL_POOLS (BUSTER_FOREIGN_LITERAL_KINDS * BUSTER_FOREIGN_LITERAL_ALIGNMENTS)

static inline bool foreign_literals_bytes(uint32_t pool)
{
    return pool < BUSTER_FOREIGN_LITERAL_ALIGNMENTS;
}

// A section to merge: its atom, its pool, and its strings or constants.
typedef struct ForeignLiteralPick ForeignLiteralPick;
struct ForeignLiteralPick
{
    AtomId atom;
    uint32_t pool;
    uint32_t entries;
};

typedef struct ForeignLiteralLane ForeignLiteralLane;
struct ForeignLiteralLane
{
    // The lane's part of the sections, of the sections' own symbols, and of the symbols and references that a map can't say:
    // each a list in the lane's own arena.
    ForeignLiteralPick* picks;
    SymbolId* sections;
    SymbolId* odd_symbols;
    FixupId* odd_fixups;
    uint32_t pick_count;
    uint32_t section_count;
    uint32_t odd_symbol_count;
    uint32_t odd_fixup_count;
    bool failed;
};

typedef struct ForeignLiterals ForeignLiterals;
struct ForeignLiterals
{
    ForeignLink* converted;
    const Foreign* foreign;
    // Lane 0's between syncs.
    Arena* arena;
    ForeignLiteralLane* lanes;
    // Each atom's section among `sections`, plus 1: the sections by pool, and in a pool in link order.
    uint32_t* sections_of;
    ForeignDebugStringSection* sections;
    ExecutableDebugStrings* maps;
    // Each section's atom, its pool's (its first section's), its first string's place in the pool, and its pool.
    AtomId* atoms;
    AtomId* homes;
    uint32_t* firsts;
    uint8_t* pool_of;
    uint32_t section_count;
    ForeignDebugStringPool* pools[BUSTER_FOREIGN_LITERAL_POOLS];
    uint32_t pool_begin[BUSTER_FOREIGN_LITERAL_POOLS + 1];
    // A bit for each symbol: a merged section's own.
    uint64_t* own_symbols;
    // By object, its debug relocations' symbols' meanings, or null; and where the sections' maps start among the debug
    // strings'.
    uint64_t** meanings;
    uint32_t first_map;
    // What the merge did, for a test: the sections' bytes, the pools', and the sections whose bytes are copied after a pool.
    uint64_t input_bytes;
    uint64_t merged_bytes;
    uint32_t whole_count;
    ForeignLinkError error;
};

bool foreign_literals_begin(ForeignLiterals* literals, ForeignLink* converted, const Foreign* foreign, uint32_t lanes, Arena* arena);

// Where the pool has the string that starts at `at` of a section, below its size, by a compare of the first 16 strings of the
// place's bucket: `*place`, or false if it isn't one of those.
BUSTER_INLINE bool foreign_literals_find(const ExecutableDebugStrings* map, uint32_t at, uint32_t* place)
{
    bool result = map->compact_strings != 0;
    if (result)
    {
        const uint32_t bucket = at / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET;
        const uint32_t first = map->index[bucket];
        const uint32_t count = map->index[bucket + 1] - first;
        const __m512i strings = _mm512_loadu_si512(map->compact_strings + first);
        const __mmask16 same = _mm512_mask_cmpeq_epi32_mask((__mmask16)_bzhi_u32(0xffff, count < 16 ? count : 16), _mm512_srli_epi32(strings, 25),
                                                            _mm512_set1_epi32((int)(at % BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET)));
        result = same != 0;
        *place = result ? map->compact_strings[first + (uint32_t)__builtin_ctz(same)] & BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK : 0;
    }
    return result;
}

uint32_t foreign_literals_place(const ForeignLiterals* literals, uint32_t s, const uint8_t* bytes, uint32_t at, bool* started);

bool foreign_literals_linear(uint8_t kind);

__attribute__((noinline)) bool foreign_literals_addend_other(const ForeignLiterals* literals, uint32_t s, const uint8_t* bytes, uint8_t kind, uint64_t at, int32_t* addend);

// The addend of a reference of kind `kind` through the own symbol of merged section `s`, whose bytes are `bytes`, once the
// symbol is at the section's first string: `at`, its place in the section before, becomes its string's distance from that
// one, which fits a field that a place in the section does. False, and nothing in `addend`, for a place that a map can't say.
BUSTER_INLINE bool foreign_literals_addend(const ForeignLiterals* literals, uint32_t s, const uint8_t* bytes, uint8_t kind, uint64_t at, int32_t* addend)
{
    uint32_t place = 0;
    bool result = literals->pool_of[s] == 0 && at < literals->sections[s].size && foreign_literals_find(&literals->maps[s], (uint32_t)at, &place);
    if (result)
    {
        *addend = (int32_t)(place - literals->firsts[s]);
    }
    else
    {
        result = foreign_literals_addend_other(literals, s, bytes, kind, at, addend);
    }
    return result;
}

void foreign_literals_lane(ForeignLiterals* literals);

void foreign_literals_follow(ForeignLiterals* literals, const AtomId* places);
