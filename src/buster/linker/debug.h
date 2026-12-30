// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Debug sections, with their strings merged.
#pragma once

#include <buster/base.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/import.h>
#include <buster/linker/write.h>
#include <buster/linker/resolve.h>
#include <buster/linker/converted.h>
#include <elf.h>

// A section whose strings are merged: its bytes (the input's, or what the streams pass decompressed), its map's
// index, and what the passes keep of it.
typedef struct ForeignDebugStringSection ForeignDebugStringSection;
struct ForeignDebugStringSection
{
    uint32_t object;
    uint32_t section;
    const uint8_t* bytes;
    uint64_t size;
    uint32_t* index;
    // Each string's start, in the high 32 bits, and its slot in the table, in the low: in its lane's scratch (pass 1).
    uint64_t* found;
    // The map's strings: each one's start and, in place of its slot, its place in the output section (pass 3), `count`
    // of them.
    uint64_t* strings;
    uint32_t* compact_strings;
    uint32_t count;
    // Where the section's kept strings start in the block, and their bytes.
    uint64_t kept_base;
    uint64_t kept_bytes;
};

// A slot's word: the hash's top bits as a tag, never zero, then the occurrence: its section's index in the pool and its
// offset, which order the occurrences as the link has them.
#define BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT 52
#define BUSTER_FOREIGN_DEBUG_STRING_SECTION_BITS 20
#define BUSTER_FOREIGN_DEBUG_STRING_OCCURRENCE_MASK ((1ull << BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT) - 1)
// The most sections a kind's pool takes: a slot's word has that many bits for one.
#define BUSTER_FOREIGN_DEBUG_STRING_SECTIONS (1u << BUSTER_FOREIGN_DEBUG_STRING_SECTION_BITS)

// A kind's sections of strings and the state its lanes share. Lane 0 writes the shared fields between syncs, but those
// that say so.
typedef struct ForeignDebugStringPool ForeignDebugStringPool;
struct ForeignDebugStringPool
{
    ForeignDebugStringSection* sections;
    uint32_t count;
    // The inclusive prefix sums of the sections' bytes, by which the lanes share them.
    uint64_t* costs;
    // Where the block starts in its output section, and the most bytes it may take there.
    uint64_t base;
    uint64_t limit;
    // The link's arena, lane 0's between syncs.
    Arena* arena;
    bool allow_compact;
    // For a test: the table's first slots (0: by the sections' bytes).
    uint64_t first_capacity;
    // The table: its slots, each slot's hash's low half, and its mask.
    uint64_t* table;
    uint32_t* hashes;
    uint64_t mask;
    // After a larger table: each slot of the one before's new slot, where its hashes were. And once the strings are
    // all in the table: each slot's string's place in the output section, where the hashes were.
    uint32_t* moved;
    uint32_t* slot_places;
    // Each lane's first failure: its section (UINT32_MAX: none), and whether it is the arena's rather than a section
    // whose last byte isn't a NUL, which the link refuses as lld does.
    uint32_t* failed_section;
    uint8_t* failed_memory;
    // The block: every distinct string once, in the order of their first occurrences.
    uint8_t* merged;
    uint64_t merged_bytes;
    ForeignLinkResult result;
    // Hot cross-lane atomics padded onto distinct cache lines from read-mostly pool fields.
    _Alignas(64) uint64_t budget;
    _Alignas(64) uint64_t inserted;
    _Alignas(64) uint64_t wanted;
    _Alignas(64) uint64_t next_section;
    uint32_t grow;
    uint32_t unfinished;
    uint32_t stop;
    // Each string's alignment in the block, less 1, for a pool of literals (linker/literals.c): 0 for a debug section's.
    // The bytes between strings are zero. And where the last string ends, by the lanes' largest.
    uint64_t align_mask;
    uint64_t end;
    // How many strings the sections have, if the producer has counted them, or 0: the table's first size.
    uint64_t strings;
};

// The hash of `length` bytes at `bytes`, none past them read: each 64 bytes whitened and through an AES round at once,
// the four lanes folded into one, and chunks chained by a final AES round (two rounds for short <=16-byte inputs).
BUSTER_INLINE uint64_t foreign_debug_string_hash(const uint8_t* bytes, uint64_t length)
{
    const __m128i key0 = _mm_set_epi64x(0x243f6a8885a308d3ll, 0x13198a2e03707344ll);
    __m128i state = _mm_cvtsi64_si128((long long)length);
    if (length <= 16)
    {
        const __m128i key1 = _mm_set_epi64x(0x452821e638d01377ll, 0x082efa98ec4e6c89ll);
        const __m128i chunk = length != 0 ? _mm_maskz_loadu_epi8((__mmask16)_bzhi_u32(0xffff, (uint32_t)length), bytes) : _mm_setzero_si128();
        state = _mm_aesenc_si128(_mm_xor_si128(chunk, key0), state);
        state = _mm_aesenc_si128(state, key1);
    }
    else if (length <= 64)
    {
        const __m512i secret = _mm512_set_epi64((long long)0x9e3779b97f4a7c15ull, 0x3c6ef372fe94f82bll, 0x1f83d9abfb41bd6bll, 0x5be0cd19137e2179ll, 0x243f6a8885a308d3ll,
                                                0x13198a2e03707344ll, 0x452821e638d01377ll, 0x082efa98ec4e6c89ll);
        const __m512i chunk = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, (uint32_t)length), bytes);
        const __m512i lanes = _mm512_aesenc_epi128(_mm512_xor_si512(chunk, secret), secret);
        const __m256i halves = _mm256_xor_si256(_mm512_castsi512_si256(lanes), _mm512_extracti64x4_epi64(lanes, 1));
        const __m128i folded = _mm_xor_si128(_mm256_castsi256_si128(halves), _mm256_extracti128_si256(halves, 1));
        state = _mm_aesenc_si128(_mm_xor_si128(state, folded), key0);
    }
    else if (length <= 128)
    {
        const __m512i secret = _mm512_set_epi64((long long)0x9e3779b97f4a7c15ull, 0x3c6ef372fe94f82bll, 0x1f83d9abfb41bd6bll, 0x5be0cd19137e2179ll, 0x243f6a8885a308d3ll,
                                                0x13198a2e03707344ll, 0x452821e638d01377ll, 0x082efa98ec4e6c89ll);
        const __m512i secret1 = _mm512_xor_si512(secret, _mm512_set1_epi64((long long)length));
        const __m512i c0 = _mm512_loadu_si512(bytes);
        const __m512i c1 = _mm512_loadu_si512(bytes + length - 64);
        const __m512i l0 = _mm512_aesenc_epi128(_mm512_xor_si512(c0, secret), secret);
        const __m512i l1 = _mm512_aesenc_epi128(_mm512_xor_si512(c1, secret1), secret1);
        const __m512i acc = _mm512_xor_si512(l0, l1);
        const __m256i halves = _mm256_xor_si256(_mm512_castsi512_si256(acc), _mm512_extracti64x4_epi64(acc, 1));
        const __m128i folded = _mm_xor_si128(_mm256_castsi256_si128(halves), _mm256_extracti128_si256(halves, 1));
        state = _mm_aesenc_si128(_mm_xor_si128(state, folded), key0);
    }
    else if (length <= 256)
    {
        const __m512i len_vec = _mm512_set1_epi64((long long)length);
        const __m512i secret = _mm512_set_epi64((long long)0x9e3779b97f4a7c15ull, 0x3c6ef372fe94f82bll, 0x1f83d9abfb41bd6bll, 0x5be0cd19137e2179ll, 0x243f6a8885a308d3ll,
                                                0x13198a2e03707344ll, 0x452821e638d01377ll, 0x082efa98ec4e6c89ll);
        const __m512i secret1 = _mm512_xor_si512(secret, len_vec);
        const __m512i secret2 = _mm512_add_epi64(secret, _mm512_set1_epi64(0x517cc1b727220a95ll));
        const __m512i secret3 = _mm512_xor_si512(secret2, len_vec);
        const __m512i l0 = _mm512_aesenc_epi128(_mm512_xor_si512(_mm512_loadu_si512(bytes), secret), secret);
        const __m512i l1 = _mm512_aesenc_epi128(_mm512_xor_si512(_mm512_loadu_si512(bytes + 64), secret1), secret1);
        const __m512i l2 = _mm512_aesenc_epi128(_mm512_xor_si512(_mm512_loadu_si512(bytes + length - 128), secret2), secret2);
        const __m512i l3 = _mm512_aesenc_epi128(_mm512_xor_si512(_mm512_loadu_si512(bytes + length - 64), secret3), secret3);
        const __m512i acc = _mm512_xor_si512(_mm512_xor_si512(l0, l1), _mm512_xor_si512(l2, l3));
        const __m256i halves = _mm256_xor_si256(_mm512_castsi512_si256(acc), _mm512_extracti64x4_epi64(acc, 1));
        const __m128i folded = _mm_xor_si128(_mm256_castsi256_si128(halves), _mm256_extracti128_si256(halves, 1));
        state = _mm_aesenc_si128(_mm_xor_si128(state, folded), key0);
    }
    else
    {
        const __m512i secret = _mm512_set_epi64((long long)0x9e3779b97f4a7c15ull, 0x3c6ef372fe94f82bll, 0x1f83d9abfb41bd6bll, 0x5be0cd19137e2179ll, 0x243f6a8885a308d3ll,
                                                0x13198a2e03707344ll, 0x452821e638d01377ll, 0x082efa98ec4e6c89ll);
        __m512i acc = _mm512_xor_si512(secret, _mm512_set1_epi64((long long)length));
        __m512i acc1 = secret;
        uint64_t at = 0;
        for (; at + 128 <= length; at += 128)
        {
            acc = _mm512_aesenc_epi128(_mm512_xor_si512(acc, _mm512_loadu_si512(bytes + at)), secret);
            acc1 = _mm512_aesenc_epi128(_mm512_xor_si512(acc1, _mm512_loadu_si512(bytes + at + 64)), secret);
        }
        acc = _mm512_xor_si512(acc, acc1);
        for (; at + 64 <= length; at += 64)
        {
            acc = _mm512_aesenc_epi128(_mm512_xor_si512(acc, _mm512_loadu_si512(bytes + at)), secret);
        }
        if (at < length)
        {
            const __m512i chunk = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, (uint32_t)(length - at)), bytes + at);
            acc = _mm512_aesenc_epi128(_mm512_xor_si512(acc, chunk), secret);
        }
        const __m256i halves = _mm256_xor_si256(_mm512_castsi512_si256(acc), _mm512_extracti64x4_epi64(acc, 1));
        const __m128i folded = _mm_xor_si128(_mm256_castsi256_si128(halves), _mm256_extracti128_si256(halves, 1));
        state = _mm_aesenc_si128(_mm_xor_si128(state, folded), key0);
    }
    return (uint64_t)_mm_cvtsi128_si64(state) ^ (uint64_t)_mm_extract_epi64(state, 1);
}

// Whether the `length` bytes and their NUL at `mine` equal the NUL-terminated string at `theirs` within `remaining` bytes.
BUSTER_INLINE bool foreign_debug_string_same_ptr(const uint8_t* mine, uint64_t length, const uint8_t* theirs, uint64_t remaining)
{
    const uint64_t total = length + 1;
    bool result = remaining > length;
    if (result && total <= 64)
    {
        const __mmask64 loaded = _bzhi_u64(~0ull, (uint32_t)total);
        result = _mm512_mask_cmpneq_epi8_mask(loaded, _mm512_maskz_loadu_epi8(loaded, mine), _mm512_maskz_loadu_epi8(loaded, theirs)) == 0;
    }
    else if (result && total <= 128)
    {
        const __mmask64 d0 = _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(mine), _mm512_loadu_si512(theirs));
        const __mmask64 d1 = _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(mine + total - 64), _mm512_loadu_si512(theirs + total - 64));
        result = (d0 | d1) == 0;
    }
    else if (result && total <= 256)
    {
        const __mmask64 d0 = _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(mine), _mm512_loadu_si512(theirs));
        const __mmask64 d1 = _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(mine + 64), _mm512_loadu_si512(theirs + 64));
        const __mmask64 d2 = _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(mine + total - 128), _mm512_loadu_si512(theirs + total - 128));
        const __mmask64 d3 = _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(mine + total - 64), _mm512_loadu_si512(theirs + total - 64));
        result = (d0 | d1 | d2 | d3) == 0;
    }
    else if (result)
    {
        uint64_t at = 0;
        for (; result && at + 64 <= total; at += 64)
        {
            result = _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(mine + at), _mm512_loadu_si512(theirs + at)) == 0;
        }
        if (result && at < total)
        {
            const __mmask64 loaded = _bzhi_u64(~0ull, (uint32_t)(total - at));
            result = _mm512_mask_cmpneq_epi8_mask(loaded, _mm512_maskz_loadu_epi8(loaded, mine + at), _mm512_maskz_loadu_epi8(loaded, theirs + at)) == 0;
        }
    }
    return result;
}

uint64_t foreign_debug_string_capacity(uint64_t wanted);

bool foreign_debug_string_proceed(const ForeignDebugStringPool* pool);

void foreign_debug_strings_merge(ForeignDebugStringPool* pool);

uint32_t foreign_debug_kind(const ImportElf* elf, const Elf64_Shdr* header);

// The plan of the debug sections' build: the parts (ExecutableDebugSections'), by kind and in input order; each
// compressed contribution, which the streams pass decompresses into its part's bytes; and each relocation section that
// relocates a kept debug section, which the relocations pass checks; with each item's cost (its bytes, or its
// entries), by which the lanes take the items, costliest first.
typedef struct ForeignDebugStream ForeignDebugStream;
struct ForeignDebugStream
{
    uint32_t object;
    uint32_t section;
    // Where it decompresses to: its part's bytes, or nothing for one of no bytes, whose stream is checked all the same.
    uint8_t* bytes;
    uint64_t size;
};

typedef struct ForeignDebugRelocations ForeignDebugRelocations;
struct ForeignDebugRelocations
{
    uint32_t object;
    uint32_t section;
    // Its target's part, or UINT32_MAX for a target of no bytes, which has none.
    uint32_t part;
    uint64_t size;
    // Relocation entry range [first, last) checked by this item, and slice group metadata for parallel checks.
    uint64_t first;
    uint64_t last;
    uint32_t group_head;
    uint32_t group_count;
    bool skips;
    uint64_t checked_first_offset;
    uint64_t checked_end;
    // Whether the writer takes a sorted copy of its entries: fields out of order, or an R_X86_64_NONE among them.
    bool sorted;
};

typedef struct ForeignDebugPlan ForeignDebugPlan;
struct ForeignDebugPlan
{
    ForeignDebugStream* streams;
    uint32_t stream_count;
    ForeignDebugRelocations* relocations;
    uint32_t relocation_count;
    // Lane plans also store the items of each pass, costliest first.
    uint32_t* stream_order;
    uint32_t* relocation_order;
    // Each object's sections' places in their kinds' output sections (UINT64_MAX for one that isn't a kept debug
    // section), and its symbols as its debug relocations take them (foreign_debug_resolve), for the objects with debug
    // sections and with relocations of them.
    uint64_t** bases;
    uint64_t** meanings;
    // Each such object's sections' parts, by section (UINT32_MAX for a section without one: not a kept debug section,
    // or one of no bytes).
    uint32_t** section_parts;
    // Each such object's sections' indices among the sections of merged strings (BUSTER_FOREIGN_DEBUG_STRINGS_NONE for
    // another section); those sections by kind, kind k's from string_begin[k] to string_begin[k + 1], in input order;
    // each kind's pool of them, which the strings' passes merge into a block of the output section at merged_base[k],
    // after the kind's other contributions; and the sections' maps, as the writer takes them.
    uint32_t** string_maps;
    ForeignDebugStringSection* string_sections;
    uint32_t string_begin[BUSTER_EXECUTABLE_DEBUG_KINDS + 1];
    ForeignDebugStringPool* pools[BUSTER_EXECUTABLE_DEBUG_KINDS];
    ExecutableDebugStrings* strings;
    ExecutableDebugPart* parts;
    uint32_t part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS + 1];
    uint64_t sizes[BUSTER_EXECUTABLE_DEBUG_KINDS];
    // Each output section's alignment: its contributions' largest, as GNU ld and lld align it.
    uint64_t alignments[BUSTER_EXECUTABLE_DEBUG_KINDS];
    // Each item's failure, which the first in the items' order is reported of.
    ForeignLinkResult* stream_results;
    ForeignLinkResult* relocation_results;
};

ForeignLinkResult foreign_debug_plan(ForeignDebugPlan* plan, const ForeignLink* output, const Foreign* foreign, const uint32_t* order, bool for_lanes, bool merge, Arena* arena);

ForeignLinkResult foreign_debug_first_failure(const ForeignLinkResult* results, uint32_t count);

ForeignLinkResult foreign_debug_check_reduce(ForeignDebugPlan* plan, const Foreign* foreign);

void foreign_debug_strings_lanes(ForeignDebugPlan* plan);

ForeignLinkResult foreign_debug_strings_result(const ForeignDebugPlan* plan);

ForeignLinkError foreign_debug_finish(ForeignDebugPlan* plan, const Foreign* foreign, ForeignLink* output, Arena* arena);

ForeignLinkResult foreign_debug_build(ForeignLink* output, const Foreign* foreign, const uint32_t* order, bool merge, Arena* arena);

void foreign_debug_inflate_lanes(ForeignDebugPlan* plan, const Foreign* foreign);

void foreign_debug_resolve_lanes(ForeignDebugPlan* plan, const ForeignLink* output, const Foreign* foreign, bool merge);

void foreign_debug_check_lanes(ForeignDebugPlan* plan, const Foreign* foreign);
