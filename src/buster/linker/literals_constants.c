// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The part of --merge-strings (linker/literals.c) that the debug strings' kernel doesn't take: the pools of constants, whose
// entries all have their section's sh_entsize, and of strings of 2- and 4-byte characters (#5899). It leaves what the
// kernel does, a pool's bytes and each section's map (ExecutableDebugStrings), so that symbols, references and the
// writer's debug relocations follow them as they do the strings: a constant is a string whose end is known.
//
// The entries were counted, so that a table never grows, and the maps are where they stay from the start. The lanes take
// the sections one at a time, in passes that each end with a sync:
//   1. Each entry is hashed, eight at a time up to 16 bytes, and put in its pool's table. A slot is the kernel's: a tag of
//      the hash and the occurrence that holds it (section and offset), of which it keeps the smallest. The entry's slot
//      goes in the map, in place of its place.
//   2. An entry that its slot still names is its value's first: each section's are counted, eight a gather.
//   3. Lane 0 places the sections' firsts one after another, in link order.
//   4. Each first's bytes go to its place, which goes beside its slot.
//   5. The map's slots become places, sixteen a gather.
// So a pool's bytes don't depend on the lanes. Putting an entry in the table stays scalar: it is a compare and swap that
// may find another lane's or this one's last.
//
// A part of linker/literals.c's module.

#include <buster/linker/literals.h>
#include <buster/linker/literals_internal.h>
#include <buster/base.h>
#include <buster/isa.h>
#include <buster/arena.h>
#include <buster/linker/link.h>
#include <buster/linker/write.h>
#include <buster/linker/debug.h>
#include <string.h>
#include <x86intrin.h>

// The entries hashed before their slots are read.
#define BUSTER_FOREIGN_CONSTANT_BATCH 32

// The characters of a block of a section that are zero, a bit each; they have 1 << `size_log2` bytes, 2 or 4.
static inline uint32_t foreign_constants_zeros(const uint8_t* bytes, uint64_t left, uint32_t size_log2)
{
    const __mmask64 loaded = _bzhi_u64(~0ull, left < 64 ? (uint32_t)left : 64);
    const __m512i block = _mm512_mask_loadu_epi8(_mm512_set1_epi8(-1), loaded, bytes);
    return size_log2 == 1 ? _mm512_testn_epi16_mask(block, block) : _mm512_testn_epi32_mask(block, block);
}

// How many strings of such characters `size` bytes have.
uint64_t foreign_constants_count(const uint8_t* bytes, uint64_t size, uint32_t size_log2)
{
    uint64_t result = 0;
    for (uint64_t at = 0; at < size; at += 64)
    {
        result += (uint64_t)__builtin_popcount(foreign_constants_zeros(bytes + at, size - at, size_log2));
    }
    return result;
}

// Where each string of such characters starts, and last where the bytes end: `starts` has room for one more than they are.
static void foreign_constants_starts(const uint8_t* bytes, uint64_t size, uint32_t size_log2, uint32_t* starts)
{
    uint32_t count = 1;
    starts[0] = 0;
    for (uint64_t at = 0; at < size; at += 64)
    {
        for (uint32_t zeros = foreign_constants_zeros(bytes + at, size - at, size_log2); zeros != 0; zeros &= zeros - 1)
        {
            starts[count] = (uint32_t)(at + (((uint64_t)__builtin_ctz(zeros) + 1) << size_log2));
            count += 1;
        }
    }
}

// Whether the string of such characters at `at` of a section ends before `end`, both within it.
bool foreign_constants_ends(const uint8_t* bytes, uint64_t at, uint64_t end, uint32_t size_log2)
{
    const uint64_t size = 1ull << size_log2;
    bool result = false;
    for (uint64_t next = at & ~(size - 1); !result && next + size < end; next += size)
    {
        uint32_t character = 0;
        memcpy(&character, bytes + next, size);
        result = character == 0;
    }
    return result;
}

// The hashes of `count` entries of 1 << `size_log2` bytes, 16 at most, by eights: each in a 128-bit lane of its own, through
// two AES rounds, and its halves folded.
static void foreign_constants_hash(const uint8_t* bytes, uint32_t count, uint32_t size_log2, uint64_t* hashes)
{
    const uint32_t size = 1u << size_log2;
    const __m512i numbers = _mm512_broadcast_i32x4(_mm_set_epi8(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0));
    const __mmask64 kept = _mm512_cmplt_epu8_mask(numbers, _mm512_set1_epi8((int8_t)size));
    // Entries 0, 2, 4 and 6 of the eight, and the ones after them.
    const __m512i lanes = _mm512_set_epi64(0x0006000600060006, 0x0006000600060006, 0x0004000400040004, 0x0004000400040004, 0x0002000200020002, 0x0002000200020002, 0, 0);
    const __m512i even = _mm512_add_epi8(numbers, _mm512_mullo_epi16(lanes, _mm512_set1_epi16((int16_t)(size * 0x0101))));
    const __m512i odd = _mm512_add_epi8(even, _mm512_set1_epi8((int8_t)size));
    const __m512i first_key = _mm512_broadcast_i32x4(_mm_set_epi64x(0x243f6a8885a308d3ll, 0x13198a2e03707344ll));
    const __m512i second_key = _mm512_broadcast_i32x4(_mm_set_epi64x(0x452821e638d01377ll, 0x082efa98ec4e6c89ll));
    for (uint32_t k = 0; k < count; k += 8)
    {
        const uint32_t left = (count - k < 8 ? count - k : 8) << size_log2;
        const uint8_t* at = bytes + ((uint64_t)k << size_log2);
        const __m512i low = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, left < 64 ? left : 64), at);
        const __m512i high = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, left > 64 ? left - 64 : 0), at + 64);
        __m512i evens = _mm512_maskz_permutex2var_epi8(kept, low, even, high);
        __m512i odds = _mm512_maskz_permutex2var_epi8(kept, low, odd, high);
        evens = _mm512_aesenc_epi128(_mm512_aesenc_epi128(_mm512_xor_si512(evens, first_key), second_key), first_key);
        odds = _mm512_aesenc_epi128(_mm512_aesenc_epi128(_mm512_xor_si512(odds, first_key), second_key), first_key);
        _mm512_storeu_si512(hashes + k, _mm512_xor_si512(_mm512_unpacklo_epi64(evens, odds), _mm512_unpackhi_epi64(evens, odds)));
    }
}

// Entries `first` on of section `index` of a pool, `count` of them, into the table, and each one's slot into the map.
// `starts` is a section of strings' (foreign_constants_starts), or null for one of constants, of 1 << `size_log2` bytes.
BUSTER_INLINE void foreign_constants_insert(ForeignDebugStringPool* pool, uint32_t index, uint32_t first, uint32_t count, const uint32_t* starts, uint32_t size_log2)
{
    const ForeignDebugStringSection* section = &pool->sections[index];
    const uint8_t* bytes = section->bytes;
    uint64_t* table = pool->table;
    const uint64_t mask = pool->mask;
    // A hash of eight entries at a time.
    uint64_t hashes[BUSTER_FOREIGN_CONSTANT_BATCH];
    if (starts == 0 && size_log2 <= 4)
    {
        foreign_constants_hash(bytes + ((uint64_t)first << size_log2), count, size_log2, hashes);
    }
    else
    {
        for (uint32_t k = 0; k < count; k += 1)
        {
            const uint64_t start = starts != 0 ? starts[first + k] : (uint64_t)(first + k) << size_log2;
            hashes[k] = foreign_debug_string_hash(bytes + start, starts != 0 ? starts[first + k + 1] - start : 1ull << size_log2);
        }
    }
    for (uint32_t k = 0; k < count; k += 1)
    {
        _mm_prefetch((const char*)&table[hashes[k] & mask], _MM_HINT_T0);
    }
    for (uint32_t k = 0; k < count; k += 1)
    {
        const uint32_t start = starts != 0 ? starts[first + k] : (first + k) << size_log2;
        const uint64_t size = starts != 0 ? starts[first + k + 1] - start : 1ull << size_log2;
        const uint64_t me = (hashes[k] >> BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT | 1) << BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT | (uint64_t)index << 32 | start;
        uint64_t slot = hashes[k] & mask;
        bool placed = false;
        while (!placed)
        {
            uint64_t word = __atomic_load_n(&table[slot], __ATOMIC_RELAXED);
            if (word == 0)
            {
                // `word` becomes the slot's, if another lane has just taken it.
                placed = __atomic_compare_exchange_n(&table[slot], &word, me, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
            }
            if (!placed && word >> BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT == me >> BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT)
            {
                const ForeignDebugStringSection* other = &pool->sections[word >> 32 & (BUSTER_FOREIGN_DEBUG_STRING_SECTIONS - 1)];
                const uint64_t offset = word & UINT32_MAX;
                placed = foreign_debug_string_same_ptr(bytes + start, size - 1, other->bytes + offset, other->size - offset);
                // The slot keeps its smallest occurrence.
                bool least = !placed || me >= word;
                while (!least)
                {
                    least = __atomic_compare_exchange_n(&table[slot], &word, me, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED) || me >= word;
                }
            }
            slot = placed ? slot : (slot + 1) & mask;
        }
        section->compact_strings[first + k] = (start % BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET) << 25 | (uint32_t)slot;
    }
}

// Of entries `first` on of section `index` of a pool, eight at most (`lanes`), those that their slots name.
BUSTER_INLINE uint32_t foreign_constants_firsts(const ForeignDebugStringPool* pool, uint32_t index, uint32_t first, __mmask8 lanes, const uint32_t* starts, uint32_t size_log2)
{
    const __m512i order = _mm512_set_epi64(7, 6, 5, 4, 3, 2, 1, 0);
    const __m256i slots = _mm256_and_si256(_mm256_maskz_loadu_epi32(lanes, pool->sections[index].compact_strings + first), _mm256_set1_epi32((int32_t)BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK));
    const __m512i words = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), lanes, slots, pool->table, sizeof(uint64_t));
    const __m512i places = starts != 0 ? _mm512_cvtepu32_epi64(_mm256_maskz_loadu_epi32(lanes, starts + first)) :
                                         _mm512_slli_epi64(_mm512_add_epi64(order, _mm512_set1_epi64(first)), size_log2);
    const __m512i mine = _mm512_or_si512(places, _mm512_set1_epi64((int64_t)((uint64_t)index << 32)));
    return _mm512_mask_cmpeq_epi64_mask(lanes, _mm512_and_si512(words, _mm512_set1_epi64((int64_t)BUSTER_FOREIGN_DEBUG_STRING_OCCURRENCE_MASK)), mine);
}

// Pass 1 for section `index` of a pool.
BUSTER_INLINE void foreign_constants_find(ForeignDebugStringPool* pool, uint32_t index, const uint32_t* starts, uint32_t size_log2)
{
    const ForeignDebugStringSection* section = &pool->sections[index];
    const uint32_t buckets = (uint32_t)((section->size + BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET - 1) / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET);
    uint32_t before = 0;
    for (uint32_t bucket = 0; bucket <= buckets; bucket += 1)
    {
        const uint32_t place = bucket * BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET;
        while (starts != 0 && before < section->count && starts[before] < place)
        {
            before += 1;
        }
        const uint32_t whole = place >> size_log2;
        section->index[bucket] = starts != 0 ? before : whole < section->count ? whole : section->count;
    }
    for (uint32_t first = 0; first < section->count; first += BUSTER_FOREIGN_CONSTANT_BATCH)
    {
        const uint32_t left = section->count - first;
        foreign_constants_insert(pool, index, first, left < BUSTER_FOREIGN_CONSTANT_BATCH ? left : BUSTER_FOREIGN_CONSTANT_BATCH, starts, size_log2);
    }
}

// Passes 2 and 4 for section `index` of a pool: its firsts' bytes, each to the pool's alignment, or, with `copy`, the firsts
// themselves to their places. Returns where the last one ends.
BUSTER_INLINE uint64_t foreign_constants_keep(ForeignDebugStringPool* pool, uint32_t index, const uint32_t* starts, uint32_t size_log2, bool copy)
{
    ForeignDebugStringSection* section = &pool->sections[index];
    const uint64_t stride = (((1ull << size_log2) - 1) | pool->align_mask) + 1;
    uint64_t at = copy ? section->kept_base : 0;
    uint64_t end = 0;
    for (uint32_t first = 0; first < section->count; first += 8)
    {
        const uint32_t left = section->count - first;
        uint32_t firsts = foreign_constants_firsts(pool, index, first, (__mmask8)_bzhi_u32(0xff, left < 8 ? left : 8), starts, size_log2);
        if (starts == 0 && !copy)
        {
            at += (uint64_t)__builtin_popcount(firsts) * stride;
            firsts = 0;
        }
        for (; firsts != 0; firsts &= firsts - 1)
        {
            const uint32_t entry = first + (uint32_t)__builtin_ctz(firsts);
            const uint64_t start = starts != 0 ? starts[entry] : (uint64_t)entry << size_log2;
            const uint64_t size = starts != 0 ? starts[entry + 1] - start : 1ull << size_log2;
            const uint64_t taken = (size + pool->align_mask) & ~pool->align_mask;
            if (copy)
            {
                if (taken <= 64)
                {
                    const __m512i entry_bytes = _mm512_maskz_loadu_epi8(_bzhi_u64(~0ull, (uint32_t)size), section->bytes + start);
                    _mm512_mask_storeu_epi8(pool->merged + at, _bzhi_u64(~0ull, (uint32_t)taken), entry_bytes);
                }
                else
                {
                    memcpy(pool->merged + at, section->bytes + start, size);
                    memset(pool->merged + at + size, 0, taken - size);
                }
                pool->slot_places[section->compact_strings[entry] & BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK] = (uint32_t)at;
                end = at + size;
            }
            at += taken;
        }
    }
    section->kept_bytes = copy ? section->kept_bytes : at;
    return end;
}

// Pass 5: a section's map's slots, each to its place.
static void foreign_constants_places(const ForeignDebugStringPool* pool, const ForeignDebugStringSection* section)
{
    const __m512i mask = _mm512_set1_epi32((int32_t)BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK);
    for (uint32_t first = 0; first < section->count; first += 16)
    {
        const uint32_t left = section->count - first;
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, left < 16 ? left : 16);
        const __m512i entries = _mm512_maskz_loadu_epi32(lanes, section->compact_strings + first);
        const __m512i places = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), lanes, _mm512_and_si512(entries, mask), pool->slot_places, sizeof(uint32_t));
        _mm512_mask_storeu_epi32(section->compact_strings + first, lanes, _mm512_or_si512(_mm512_andnot_si512(mask, entries), places));
    }
}

// A pass over section `index` of a pool, of constants of 1 << `size_log2` bytes, or, with `strings`, of strings of such
// characters, whose starts it finds in `arena`. Returns false if that can't hold them.
bool foreign_constants_section(ForeignDebugStringPool* pool, uint32_t index, uint32_t size_log2, bool strings, ForeignConstantsPass pass, Arena* arena)
{
    const ForeignDebugStringSection* section = &pool->sections[index];
    const uint64_t mark = arena->length;
    const bool scanned = strings && pass != FOREIGN_CONSTANTS_PLACES;
    uint32_t* starts = scanned ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)section->count + 1) : 0;
    const bool result = !scanned || starts != 0;
    if (result && scanned)
    {
        foreign_constants_starts(section->bytes, section->size, size_log2, starts);
    }
    if (pass == FOREIGN_CONSTANTS_PLACES)
    {
        foreign_constants_places(pool, section);
    }
    else if (result && pass == FOREIGN_CONSTANTS_FIND)
    {
        foreign_constants_find(pool, index, starts, size_log2);
    }
    else if (result)
    {
        const uint64_t end = foreign_constants_keep(pool, index, starts, size_log2, pass == FOREIGN_CONSTANTS_COPY);
        if (end != 0)
        {
            __atomic_fetch_max(&pool->end, end, __ATOMIC_RELAXED);
        }
    }
    arena_pop_to(arena, mark);
    return result;
}
