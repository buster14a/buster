// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// --merge-strings: the loaded sections of string literals and constants (SHF_MERGE) merged, by every lane of the link's
// group, between the conversion, or section GC, and the write. Each distinct string or constant is in the output once for
// each alignment that its sections have, as mold writes them: no string shares another's end (#3044's suffix sharing,
// worth 0 and 16 bytes on #4273's programs), and an entry keeps its section's alignment, as C's _Alignas may ask for more
// than a constant's size. A string here is an entry of either kind.
//
// There is a pool for each kind of entry, by its characters' or its own size, and alignment. The debug strings' kernel
// (foreign_debug_strings_merge, #4444) merges those of one-byte strings, the atoms of BUSTER_LINK_CLASS_STRINGS, and
// linker/literals_constants.c the others: they leave the pool's bytes, and each section's map from a place in it to one in
// the pool (ExecutableDebugStrings). The pool's bytes become its first section's atom's, and the other sections' atoms
// are empty. Then what refers to a string moves with it, by ELF's rule for a section to merge:
//   - A symbol of its own is to its string: the symbol moves, and no reference to it changes, whatever its kind.
//   - A reference through the section's own symbol (BUSTER_LINK_SYMBOL_SECTION) is to the place that the symbol and the
//     addend make together: the symbol moves to where the section's first string went, and each such reference's addend
//     becomes the distance from there to its own string.
//   - A debug section's reference through the section's symbol reads the map as the writer applies it: the symbol's
//     meaning (ExecutableDebugPart.meanings) becomes a place in the section's map. One to another symbol needs nothing.
// No assembler writes a PC-relative reference through a section's symbol with the instruction's bias in its addend: of
// 132,306 references through one in 22,058 objects of GCC, GNU as, rustc and clang, every one is to a string's start
// (#5846). They make none through the symbol of a section of constants, whose every fourth byte may be a start.
//
// A section stays as it is if it has relocations, if its last character isn't zero or it isn't a whole number of entries,
// if it is aligned past a page, or if its name is a C identifier, which a __start_ and __stop_ group is made of. What a map
// can't say keeps the section's own bytes, in its order, after its pool's strings: a symbol whose size passes its string's
// end, or that is at the section's end; and a reference through the section's symbol to a place outside it, to one inside a
// string, or in the zeros before an aligned one, where 4 bytes on is a string's start, which may be one with an instruction's bias, or
// a PC-relative one to a constant, but to the start of one of 16 bytes or more. Only those symbols and references are to
// the copy.
//
// With a SECTIONS script the writer's scripted layout merges the strings itself (executable_script_dedup_strings), and
// this pass doesn't run.
//
// Include after linker/convert.c, linker/debug.c and linker/write.c.
#include <buster/base.h>
#include <buster/linker/literals_constants.c>

// The pools: one for each kind of entry and each alignment to a page's. The kinds are strings of characters of 1, 2 and 4
// bytes, and constants of 2 to 64.
#define BUSTER_FOREIGN_LITERAL_ALIGNMENTS 13
#define BUSTER_FOREIGN_LITERAL_STRING_KINDS 3
#define BUSTER_FOREIGN_LITERAL_KINDS 9
#define BUSTER_FOREIGN_LITERAL_POOLS (BUSTER_FOREIGN_LITERAL_KINDS * BUSTER_FOREIGN_LITERAL_ALIGNMENTS)
// A pool's bytes are reached by 32-bit signed addends.
#define BUSTER_FOREIGN_LITERAL_LIMIT ((uint64_t)INT32_MAX - (1ull << BUSTER_FOREIGN_LITERAL_ALIGNMENTS))

// The log2 of a pool's alignment, and of its characters' bytes, or its constants'.
static inline uint32_t foreign_literals_alignment_log2(uint32_t pool)
{
    return pool % BUSTER_FOREIGN_LITERAL_ALIGNMENTS;
}

static inline uint32_t foreign_literals_size_log2(uint32_t pool)
{
    const uint32_t kind = pool / BUSTER_FOREIGN_LITERAL_ALIGNMENTS;
    return kind < BUSTER_FOREIGN_LITERAL_STRING_KINDS ? kind : kind - BUSTER_FOREIGN_LITERAL_STRING_KINDS + 1;
}

// Whether a pool's entries are constants, and whether they are the kernel's, strings of one-byte characters.
static inline bool foreign_literals_constants(uint32_t pool)
{
    return pool >= BUSTER_FOREIGN_LITERAL_STRING_KINDS * BUSTER_FOREIGN_LITERAL_ALIGNMENTS;
}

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

// The state of a merge of `converted`'s literals by `lanes` lanes, before their round (foreign_literals_lane). Returns
// false if the arena can't hold it.
static bool foreign_literals_begin(ForeignLiterals* literals, ForeignLink* converted, const Foreign* foreign, uint32_t lanes, Arena* arena)
{
    const Link* link = &converted->link;
    *literals = (ForeignLiterals){ .converted = converted, .foreign = foreign, .arena = arena };
    literals->lanes = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLiteralLane, lanes);
    literals->sections_of = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)link->atoms.count + 1);
    literals->own_symbols = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, ((uint64_t)link->symbols.count + 63) / 64 + 1);
    const bool result = literals->lanes != 0 && literals->sections_of != 0 && literals->own_symbols != 0;
    literals->error = result ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
    if (result)
    {
        memset(literals->lanes, 0, lanes * sizeof(ForeignLiteralLane));
    }
    return result;
}

// Adds `id` to a lane's list: `list`, of `count` ids so far, the last thing in `arena`.
static bool foreign_literals_note(Arena* arena, uint32_t** list, uint32_t* count, uint32_t id)
{
    uint32_t* room = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, 1);
    if (room != 0)
    {
        *list = *count == 0 ? room : *list;
        *room = id;
        *count += 1;
    }
    return room != 0;
}

// Whether every lane goes on: none has failed, nor lane 0 the merge.
static bool foreign_literals_proceed(ForeignLiterals* literals)
{
    lane_sync();
    // Lane 0's to say: the others don't read the error while it may write it.
    bool more = false;
    if (lane_index() == 0)
    {
        for (uint32_t lane = 0; lane < lane_count(); lane += 1)
        {
            literals->error = literals->lanes[lane].failed && literals->error == FOREIGN_LINK_ERROR_NONE ? FOREIGN_LINK_ERROR_MEMORY : literals->error;
        }
        more = literals->error == FOREIGN_LINK_ERROR_NONE;
    }
    return lane_broadcast(more ? 1 : 0, 0) != 0;
}

// How many strings a section has: its NULs, 64 bytes a compare.
static uint64_t foreign_literals_count(const uint8_t* bytes, uint64_t size)
{
    uint64_t result = 0;
    for (uint64_t at = 0; at < size; at += 64)
    {
        const __mmask64 loaded = _bzhi_u64(~0ull, size - at < 64 ? (uint32_t)(size - at) : 64);
        const __m512i block = _mm512_maskz_loadu_epi8(loaded, bytes + at);
        result += (uint64_t)__builtin_popcountll(_mm512_mask_testn_epi8_mask(loaded, block, block));
    }
    return result;
}

// How a section of `size` bytes is merged, if it is: an atom of BUSTER_LINK_CLASS_STRINGS, or one of read-only data that is
// SHF_MERGE and has no name of its own (import_section_name_is_kept).
static bool foreign_literals_pick(const LinkAtoms* atoms, AtomId atom, ForeignLiteralPick* pick)
{
    const uint64_t size = atoms->size[atom];
    const uint8_t* bytes = atoms->bytes[atom];
    const bool narrow = atoms->class[atom] == BUSTER_LINK_CLASS_STRINGS;
    const uint64_t entry = narrow ? 1 : atoms->entsize[atom];
    const bool strings = narrow || (atoms->flags[atom] & SHF_STRINGS) != 0;
    const bool sized = narrow || ((entry & (entry - 1)) == 0 && entry >= 2 && entry <= (strings ? 4 : 64) && atoms->type[atom] == SHT_PROGBITS && atoms->section[atom].length == 0);
    bool result = atom != 0 && size != 0 && size < BUSTER_FOREIGN_LITERAL_LIMIT && atoms->unit[atom] != BUSTER_LINK_UNIT_SHARED &&
                  atoms->alignment_log2[atom] < BUSTER_FOREIGN_LITERAL_ALIGNMENTS && atoms->fixup_count[atom] == 0 && bytes != 0 && sized && size % entry == 0;
    if (result)
    {
        const uint32_t size_log2 = (uint32_t)__builtin_ctzll(entry);
        const uint32_t alignment = atoms->alignment_log2[atom] > size_log2 ? atoms->alignment_log2[atom] : size_log2;
        const uint32_t kind = strings ? size_log2 : BUSTER_FOREIGN_LITERAL_STRING_KINDS + size_log2 - 1;
        const uint64_t entries = narrow ? foreign_literals_count(bytes, size) : strings ? foreign_constants_count(bytes, size, size_log2) : size >> size_log2;
        const uint32_t zero = 0;
        *pick = (ForeignLiteralPick){ .atom = atom, .pool = kind * BUSTER_FOREIGN_LITERAL_ALIGNMENTS + alignment, .entries = (uint32_t)entries };
        result = !strings || memcmp(bytes + size - entry, &zero, entry) == 0;
    }
    return result;
}

// This lane's part of the sections to merge, in link order, 64 atoms' classes a compare and then the flags of those of
// read-only data 8 at a time; and its part of sections_of cleared.
static void foreign_literals_select(ForeignLiterals* literals, ForeignLiteralLane* mine, Arena* arena)
{
    const LinkAtoms* atoms = &literals->converted->link.atoms;
    const Range64 range = lane_range(atoms->count);
    const __m512i strings = _mm512_set1_epi8(BUSTER_LINK_CLASS_STRINGS);
    const __m512i data = _mm512_set1_epi8(BUSTER_LINK_CLASS_RODATA);
    memset(literals->sections_of + range.begin, 0, (range.end - range.begin) * sizeof(uint32_t));
    for (uint64_t first = range.begin; first < range.end; first += 64)
    {
        const uint64_t left = range.end - first;
        const __mmask64 lanes = _bzhi_u64(~0ull, left < 64 ? (uint32_t)left : 64);
        const __m512i classes = _mm512_maskz_loadu_epi8(lanes, atoms->class + first);
        const uint64_t others = _mm512_mask_cmpeq_epi8_mask(lanes, classes, data);
        uint64_t hits = _mm512_mask_cmpeq_epi8_mask(lanes, classes, strings);
        for (uint32_t at = 0; others != 0 && at < 64; at += 8)
        {
            const __mmask8 some = (__mmask8)(others >> at);
            if (some != 0)
            {
                hits |= (uint64_t)_mm512_mask_test_epi64_mask(some, _mm512_maskz_loadu_epi64(some, atoms->flags + first + at), _mm512_set1_epi64(SHF_MERGE)) << at;
            }
        }
        for (; hits != 0; hits &= hits - 1)
        {
            ForeignLiteralPick pick;
            if (foreign_literals_pick(atoms, (AtomId)(first + (uint64_t)__builtin_ctzll(hits)), &pick))
            {
                ForeignLiteralPick* room = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignLiteralPick, 1);
                mine->failed = room == 0 || mine->failed;
                if (room != 0)
                {
                    mine->picks = mine->pick_count == 0 ? room : mine->picks;
                    *room = pick;
                    mine->pick_count += 1;
                }
            }
        }
    }
}

// The most bytes that a section's strings take of a pool that isn't the kernel's, if each is a new one.
static uint64_t foreign_literals_bound(const LinkAtoms* atoms, const ForeignLiteralPick* pick)
{
    const uint64_t alignment = 1ull << foreign_literals_alignment_log2(pick->pool);
    return foreign_literals_constants(pick->pool) ? pick->entries * alignment : atoms->size[pick->atom] + pick->entries * (alignment - 1);
}

// Lane 0, once every lane has its sections: the pools, each with its sections in link order and room for their maps. A pool
// takes as many sections as a slot of the kernel's can name, and one that isn't the kernel's as many as a map's 32-bit
// entries can say the places of; the rest stay as they are.
static void foreign_literals_plan(ForeignLiterals* literals)
{
    const LinkAtoms* atoms = &literals->converted->link.atoms;
    Arena* arena = literals->arena;
    uint32_t counts[BUSTER_FOREIGN_LITERAL_POOLS] = { 0 };
    uint64_t strings_of[BUSTER_FOREIGN_LITERAL_POOLS] = { 0 };
    uint64_t bounds[BUSTER_FOREIGN_LITERAL_POOLS] = { 0 };
    uint64_t buckets = 0;
    uint64_t entries = 0;
    for (uint32_t lane = 0; lane < lane_count(); lane += 1)
    {
        const ForeignLiteralLane* theirs = &literals->lanes[lane];
        for (uint32_t i = 0; i < theirs->pick_count; i += 1)
        {
            const ForeignLiteralPick* pick = &theirs->picks[i];
            const bool narrow = foreign_literals_bytes(pick->pool);
            // Past the limit once, a pool takes none after it.
            bounds[pick->pool] += narrow ? 0 : foreign_literals_bound(atoms, pick);
            if (counts[pick->pool] < BUSTER_FOREIGN_DEBUG_STRING_SECTIONS && bounds[pick->pool] < BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_LIMIT)
            {
                counts[pick->pool] += 1;
                strings_of[pick->pool] += pick->entries;
                entries += narrow ? 0 : pick->entries;
                buckets += (atoms->size[pick->atom] + BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET - 1) / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET + 1;
            }
        }
    }
    uint32_t next[BUSTER_FOREIGN_LITERAL_POOLS];
    for (uint32_t pool = 0; pool < BUSTER_FOREIGN_LITERAL_POOLS; pool += 1)
    {
        next[pool] = literals->pool_begin[pool];
        literals->pool_begin[pool + 1] = literals->pool_begin[pool] + counts[pool];
    }
    const uint32_t count = literals->pool_begin[BUSTER_FOREIGN_LITERAL_POOLS];
    literals->section_count = count;
    if (count != 0)
    {
        literals->sections = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDebugStringSection, count);
        literals->maps = BUSTER_ARENA_PUSH_ARRAY(arena, ExecutableDebugStrings, count);
        literals->atoms = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, count);
        literals->homes = BUSTER_ARENA_PUSH_ARRAY(arena, AtomId, count);
        literals->firsts = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, count);
        literals->pool_of = BUSTER_ARENA_PUSH_ARRAY(arena, uint8_t, count);
        uint64_t* costs = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count);
        uint32_t* index = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, buckets);
        // The maps of the pools that aren't the kernel's, which makes its own, with what a load of 16 reads past them.
        uint32_t* places = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, entries + 16);
        bool held = literals->sections != 0 && literals->maps != 0 && literals->atoms != 0 && literals->homes != 0 && literals->firsts != 0 && literals->pool_of != 0 && costs != 0 &&
                    index != 0 && places != 0;
        for (uint32_t lane = 0; held && lane < lane_count(); lane += 1)
        {
            const ForeignLiteralLane* theirs = &literals->lanes[lane];
            for (uint32_t i = 0; i < theirs->pick_count; i += 1)
            {
                const AtomId atom = theirs->picks[i].atom;
                const uint32_t pool = theirs->picks[i].pool;
                const uint32_t section = next[pool];
                if (section < literals->pool_begin[pool + 1])
                {
                    const uint64_t size = atoms->size[atom];
                    literals->sections[section] = (ForeignDebugStringSection){ .section = atom, .bytes = atoms->bytes[atom], .size = size, .index = index };
                    literals->atoms[section] = atom;
                    literals->homes[section] = literals->atoms[literals->pool_begin[pool]];
                    literals->pool_of[section] = (uint8_t)pool;
                    literals->sections_of[atom] = section + 1;
                    costs[section] = size + (section != literals->pool_begin[pool] ? costs[section - 1] : 0);
                    literals->input_bytes += size;
                    index += (size + BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET - 1) / BUSTER_EXECUTABLE_DEBUG_STRING_BUCKET + 1;
                    next[pool] += 1;
                    if (!foreign_literals_bytes(pool))
                    {
                        literals->sections[section].count = theirs->picks[i].entries;
                        literals->sections[section].compact_strings = places;
                        places += theirs->picks[i].entries;
                    }
                }
            }
        }
        if (held)
        {
            memset(places, 0, 16 * sizeof(*places));
        }
        for (uint32_t pool = 0; held && pool < BUSTER_FOREIGN_LITERAL_POOLS; pool += 1)
        {
            if (counts[pool] != 0)
            {
                ForeignDebugStringPool* strings = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignDebugStringPool, 1);
                held = strings != 0;
                if (held)
                {
                    *strings = (ForeignDebugStringPool){
                        .sections = literals->sections + literals->pool_begin[pool],
                        .count = counts[pool],
                        .costs = costs + literals->pool_begin[pool],
                        .limit = BUSTER_FOREIGN_LITERAL_LIMIT,
                        .align_mask = (1ull << foreign_literals_alignment_log2(pool)) - 1,
                        .arena = arena,
                        .allow_compact = true,
                        .strings = strings_of[pool],
                    };
                    literals->pools[pool] = strings;
                }
            }
        }
        literals->error = held ? literals->error : FOREIGN_LINK_ERROR_MEMORY;
    }
}

// Lane 0, for the pools that aren't the kernel's, once their sections' firsts are counted: each section's place, and the
// pool's bytes.
static void foreign_literals_place_entries(ForeignLiterals* literals)
{
    for (uint32_t pool = BUSTER_FOREIGN_LITERAL_ALIGNMENTS; pool < BUSTER_FOREIGN_LITERAL_POOLS; pool += 1)
    {
        ForeignDebugStringPool* entries = literals->pools[pool];
        uint64_t bytes = 0;
        for (uint32_t s = literals->pool_begin[pool]; s < literals->pool_begin[pool + 1]; s += 1)
        {
            literals->sections[s].kept_base = bytes;
            bytes += literals->sections[s].kept_bytes;
        }
        if (entries != 0)
        {
            entries->merged = arena_push(literals->arena, bytes, 1);
            literals->error = entries->merged != 0 ? literals->error : FOREIGN_LINK_ERROR_MEMORY;
        }
    }
}

// Lane 0, for the pools that aren't the kernel's: a table for each in `arena`, of at most two thirds of its slots taken. A
// slot's number fits an entry of a map, since each entry of a pool has 2 bytes of it or more.
static void foreign_literals_tables(ForeignLiterals* literals, Arena* arena)
{
    for (uint32_t pool = BUSTER_FOREIGN_LITERAL_ALIGNMENTS; pool < BUSTER_FOREIGN_LITERAL_POOLS; pool += 1)
    {
        ForeignDebugStringPool* entries = literals->pools[pool];
        if (entries != 0)
        {
            const uint64_t capacity = foreign_debug_string_capacity(entries->strings + entries->strings / 2);
            entries->table = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, capacity);
            entries->slot_places = BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity);
            entries->mask = capacity - 1;
            literals->error = entries->table != 0 && entries->slot_places != 0 ? literals->error : FOREIGN_LINK_ERROR_MEMORY;
        }
    }
}

// Lane 0, for the pools that aren't the kernel's, once their maps have their places: their bytes, without the last entry's
// own padding, and no tables, which were lane 0's.
static void foreign_literals_close_entries(ForeignLiterals* literals)
{
    for (uint32_t pool = BUSTER_FOREIGN_LITERAL_ALIGNMENTS; pool < BUSTER_FOREIGN_LITERAL_POOLS; pool += 1)
    {
        ForeignDebugStringPool* entries = literals->pools[pool];
        if (entries != 0)
        {
            entries->merged_bytes = entries->end;
            entries->table = 0;
            entries->slot_places = 0;
        }
    }
}

// Every lane, for the pools that aren't the kernel's: their entries merged, by linker/literals_constants.c's passes. Returns
// whether every lane goes on.
static bool foreign_literals_entries(ForeignLiterals* literals)
{
    const uint32_t begin = literals->pool_begin[BUSTER_FOREIGN_LITERAL_ALIGNMENTS];
    const uint32_t count = literals->section_count - begin;
    ForeignLiteralLane* mine = &literals->lanes[lane_index()];
    bool more = true;
    if (count != 0)
    {
        // Memory that the strings' merge has touched.
        Scratch scratch = scratch_begin(literals->arena);
        if (lane_index() == 0)
        {
            foreign_literals_tables(literals, scratch.arena);
        }
        more = foreign_literals_proceed(literals);
        for (uint32_t pool = BUSTER_FOREIGN_LITERAL_ALIGNMENTS; more && pool < BUSTER_FOREIGN_LITERAL_POOLS; pool += 1)
        {
            const ForeignDebugStringPool* entries = literals->pools[pool];
            const Range64 range = entries != 0 ? lane_range(entries->mask + 1) : (Range64){ 0 };
            if (range.begin < range.end)
            {
                memset(entries->table + range.begin, 0, (range.end - range.begin) * sizeof(*entries->table));
            }
        }
        lane_sync();
        for (uint32_t pass = FOREIGN_CONSTANTS_FIND; more && pass <= FOREIGN_CONSTANTS_PLACES; pass += 1)
        {
            for (uint64_t taken = lane_take(count); taken < count; taken = lane_take(count))
            {
                const uint32_t s = begin + (uint32_t)taken;
                const uint32_t pool = literals->pool_of[s];
                mine->failed = !foreign_constants_section(literals->pools[pool], s - literals->pool_begin[pool], foreign_literals_size_log2(pool), !foreign_literals_constants(pool),
                                                          (ForeignConstantsPass)pass, scratch.arena) || mine->failed;
            }
            more = foreign_literals_proceed(literals);
            if (more && pass == FOREIGN_CONSTANTS_COUNT)
            {
                if (lane_index() == 0)
                {
                    foreign_literals_place_entries(literals);
                }
                more = foreign_literals_proceed(literals);
            }
        }
        if (more && lane_index() == 0)
        {
            foreign_literals_close_entries(literals);
        }
        lane_sync();
        scratch_end(scratch);
    }
    return more;
}

// Lane 0, once the strings are merged: the sections' maps, and those of the objects' debug relocations.
static void foreign_literals_map(ForeignLiterals* literals)
{
    ExecutableDebugSections* debug = &literals->converted->debug;
    for (uint32_t pool = 0; pool < BUSTER_FOREIGN_LITERAL_POOLS; pool += 1)
    {
        const ForeignDebugStringPool* strings = literals->pools[pool];
        if (strings != 0)
        {
            literals->error = literals->error == FOREIGN_LINK_ERROR_NONE ? strings->result.error : literals->error;
            literals->merged_bytes += strings->merged_bytes;
        }
    }
    for (uint32_t s = 0; literals->error == FOREIGN_LINK_ERROR_NONE && s < literals->section_count; s += 1)
    {
        const ForeignDebugStringSection* section = &literals->sections[s];
        literals->maps[s] = (ExecutableDebugStrings){ .index = section->index, .strings = section->strings, .compact_strings = section->compact_strings, .size = section->size };
        literals->firsts[s] = section->compact_strings != 0 ? section->compact_strings[0] & BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK : (uint32_t)section->strings[0];
    }
    const uint32_t parts = debug->part_begin[BUSTER_EXECUTABLE_DEBUG_KINDS];
    if (literals->error == FOREIGN_LINK_ERROR_NONE && parts != 0)
    {
        literals->first_map = debug->string_count;
        literals->meanings = BUSTER_ARENA_PUSH_ARRAY(literals->arena, uint64_t*, literals->foreign->object_count);
        literals->error = literals->meanings != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
        if (literals->meanings != 0)
        {
            memset(literals->meanings, 0, (uint64_t)literals->foreign->object_count * sizeof(*literals->meanings));
        }
        // An object's parts share its table, which the conversion, or section GC, made in the link's arena.
        for (uint32_t p = 0; literals->meanings != 0 && p < parts; p += 1)
        {
            if (debug->parts[p].meanings != 0)
            {
                literals->meanings[debug->parts[p].owner] = (uint64_t*)debug->parts[p].meanings;
            }
        }
    }
}

// Whether a string of characters of 1 << `size_log2` bytes starts at `at` of a section, below its size.
static inline bool foreign_literals_starts(const uint8_t* bytes, uint64_t at, uint32_t size_log2)
{
    const uint32_t size = 1u << size_log2;
    bool result = at == 0;
    if (!result && (at & (size - 1)) == 0)
    {
        const __m128i before = _mm_maskz_loadu_epi8((__mmask16)((1u << size) - 1), bytes + at - size);
        result = _mm_cvtsi128_si32(before) == 0;
    }
    return result;
}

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

// Where the pool has place `at` of section `s`, whose bytes are `bytes`, below its size: a compiler's reference is to a
// string's start (foreign_literals_find), or to a constant's, whose number says where its entry of the map is. `started`
// says whether it is a start.
static uint32_t foreign_literals_place(const ForeignLiterals* literals, uint32_t s, const uint8_t* bytes, uint32_t at, bool* started)
{
    const ExecutableDebugStrings* map = &literals->maps[s];
    const uint32_t pool = literals->pool_of[s];
    const uint32_t size_log2 = foreign_literals_size_log2(pool);
    uint32_t result = 0;
    if (foreign_literals_constants(pool))
    {
        const uint32_t inside = at & ((1u << size_log2) - 1);
        result = (map->compact_strings[at >> size_log2] & BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK) + inside;
        *started = inside == 0;
    }
    else
    {
        *started = foreign_literals_find(map, at, &result);
        if (!*started)
        {
            uint64_t place = 0;
            executable_debug_string_place(map, at, &place);
            result = (uint32_t)place;
            *started = foreign_literals_starts(bytes, at, size_log2);
        }
    }
    return result;
}

// Whether a map can say where a symbol of `size` bytes at `value` of section `s` goes: it is in the section, and no longer
// than what its string has from there.
static bool foreign_literals_holds(const ForeignLiterals* literals, uint32_t s, uint64_t value, uint64_t size)
{
    const ForeignDebugStringSection* section = &literals->sections[s];
    const uint32_t pool = literals->pool_of[s];
    const uint32_t size_log2 = foreign_literals_size_log2(pool);
    bool result = value < section->size && size <= section->size - value;
    if (result && foreign_literals_constants(pool))
    {
        const uint64_t entry = 1ull << size_log2;
        result = (value & (entry - 1)) + size <= entry;
    }
    else if (result && !foreign_literals_bytes(pool))
    {
        result = !foreign_constants_ends(section->bytes, value, value + size, size_log2);
    }
    else if (result)
    {
        result = size <= 1 || memchr(section->bytes + value, 0, size - 1) == 0;
    }
    return result;
}

// This lane's symbols in merged sections, 16 atoms a gather: one of its own moves with its string, and a section's own is
// noted, with its bit. The lanes share the symbols by whole words of the bits.
static void foreign_literals_symbols(ForeignLiterals* literals, ForeignLiteralLane* mine, Arena* sections, Arena* odd)
{
    LinkSymbols* symbols = &literals->converted->link.symbols;
    const Range64 range = lane_range(((uint64_t)symbols->count + 63) / 64);
    for (uint64_t word = range.begin; word < range.end; word += 1)
    {
        const uint64_t begin = 64 * word;
        const uint64_t end = symbols->count - begin < 64 ? symbols->count : begin + 64;
        uint64_t own = 0;
        for (uint64_t first = begin; first < end; first += 16)
        {
            const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, end - first < 16 ? (uint32_t)(end - first) : 16);
            const __m512i atoms = _mm512_maskz_loadu_epi32(lanes, symbols->atom + first);
            const __m512i found = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), lanes, atoms, literals->sections_of, sizeof(uint32_t));
            for (uint32_t hits = _mm512_test_epi32_mask(found, found); hits != 0; hits &= hits - 1)
            {
                const SymbolId symbol = (SymbolId)(first + (uint64_t)__builtin_ctz(hits));
                const uint32_t s = literals->sections_of[symbols->atom[symbol]] - 1;
                const uint64_t value = symbols->value[symbol];
                if ((symbols->flags[symbol] & BUSTER_LINK_SYMBOL_TYPE) == BUSTER_LINK_SYMBOL_SECTION)
                {
                    own |= 1ull << (symbol - begin);
                    mine->failed = !foreign_literals_note(sections, &mine->sections, &mine->section_count, symbol) || mine->failed;
                }
                else if (!foreign_literals_holds(literals, s, value, symbols->size[symbol]))
                {
                    mine->failed = !foreign_literals_note(odd, &mine->odd_symbols, &mine->odd_symbol_count, symbol) || mine->failed;
                }
                else
                {
                    bool started = false;
                    symbols->value[symbol] = foreign_literals_place(literals, s, literals->sections[s].bytes, (uint32_t)value, &started);
                    symbols->atom[symbol] = literals->homes[s];
                }
            }
        }
        literals->own_symbols[word] = own;
    }
}

// Whether a reference's value is its symbol's address and its addend, less what doesn't depend on either: then the
// addend can say which string. Another, through the GOT or of a size, is the symbol's alone.
static bool foreign_literals_linear(uint8_t kind)
{
    const uint32_t linear = 1u << BUSTER_LINK_FIXUP_CALL | 1u << BUSTER_LINK_FIXUP_PC32 | 1u << BUSTER_LINK_FIXUP_ABS64 | 1u << BUSTER_LINK_FIXUP_PC64 |
                            1u << BUSTER_LINK_FIXUP_ABS32 | 1u << BUSTER_LINK_FIXUP_ABS32S | 1u << BUSTER_LINK_FIXUP_GOTOFF64 | 1u << BUSTER_LINK_FIXUP_ABS8 |
                            1u << BUSTER_LINK_FIXUP_ABS16 | 1u << BUSTER_LINK_FIXUP_PC8 | 1u << BUSTER_LINK_FIXUP_PC16 | 1u << BUSTER_LINK_FIXUP_GOTOFF32;
    return (linear >> kind & 1) != 0;
}

// Whether a reference's value is from its own place, as an instruction's operand is, whose addend may have the bias of the
// instruction's end.
static bool foreign_literals_relative(uint8_t kind)
{
    const uint32_t relative = 1u << BUSTER_LINK_FIXUP_CALL | 1u << BUSTER_LINK_FIXUP_PC32 | 1u << BUSTER_LINK_FIXUP_PC64 | 1u << BUSTER_LINK_FIXUP_PC8 | 1u << BUSTER_LINK_FIXUP_PC16;
    return (relative >> kind & 1) != 0;
}

// foreign_literals_addend for what isn't the start of an unaligned one-byte string: out of the loop over the references, whose
// constants a call would drop.
__attribute__((noinline)) static bool foreign_literals_addend_other(const ForeignLiterals* literals, uint32_t s, const uint8_t* bytes, uint8_t kind, uint64_t at, int32_t* addend)
{
    const uint64_t size = literals->sections[s].size;
    const uint32_t pool = literals->pool_of[s];
    bool started = false;
    const uint32_t place = at < size ? foreign_literals_place(literals, s, bytes, (uint32_t)at, &started) : 0;
    bool biased = false;
    if (foreign_literals_constants(pool))
    {
        // A place that any bias of an instruction keeps in its entry is the start of a large one.
        biased = foreign_literals_relative(kind) && (!started || foreign_literals_size_log2(pool) < 4);
    }
    else if (!started || _bzhi_u64(at, foreign_literals_alignment_log2(pool)) != 0)
    {
        // A place in a string, or in the zeros before an aligned one: where 4 bytes on is a string's start, that may be meant,
        // with the bias of an instruction that ends with its field.
        biased = at < size && size - at > 4 && foreign_literals_starts(bytes, at + 4, foreign_literals_size_log2(pool));
    }
    const bool result = at < size && !biased;
    if (result)
    {
        *addend = (int32_t)(place - literals->firsts[s]);
    }
    return result;
}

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

// This lane's references through merged sections' own symbols, 16 targets a gather of their bits: each one's addend
// becomes its string's distance from the section's first.
static void foreign_literals_fixups(ForeignLiterals* literals, ForeignLiteralLane* mine, Arena* odd)
{
    const Link* link = &literals->converted->link;
    const LinkFixups* fixups = &link->fixups;
    const Range64 range = lane_range(fixups->count);
    for (uint64_t first = range.begin; first < range.end; first += 16)
    {
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, range.end - first < 16 ? (uint32_t)(range.end - first) : 16);
        const __m512i targets = _mm512_maskz_loadu_epi32(lanes, fixups->target + first);
        const __m512i words = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), lanes, _mm512_srli_epi32(targets, 5), literals->own_symbols, sizeof(uint32_t));
        const __m512i bits = _mm512_sllv_epi32(_mm512_set1_epi32(1), _mm512_and_si512(targets, _mm512_set1_epi32(31)));
        for (uint32_t hits = _mm512_mask_test_epi32_mask(lanes, words, bits); hits != 0; hits &= hits - 1)
        {
            const FixupId fixup = (FixupId)(first + (uint64_t)__builtin_ctz(hits));
            const uint8_t kind = fixups->kind[fixup] & BUSTER_LINK_FIXUP_KIND;
            if (foreign_literals_linear(kind))
            {
                const uint32_t s = literals->sections_of[link->symbols.atom[fixups->target[fixup]]] - 1;
                // A place below the section's size fits the field: the addend isn't a wide one.
                if (!foreign_literals_addend(literals, s, literals->sections[s].bytes, kind, (uint64_t)link_fixup_addend(link, fixup), &fixups->addend[fixup]))
                {
                    mine->failed = !foreign_literals_note(odd, &mine->odd_fixups, &mine->odd_fixup_count, fixup) || mine->failed;
                }
            }
        }
    }
}

// This lane's objects' debug relocations: a merged section's own symbol among their meanings then means a place in the
// section's map.
static void foreign_literals_meanings(const ForeignLiterals* literals)
{
    const Link* link = &literals->converted->link;
    const uint32_t objects = literals->foreign->object_count;
    const __m512i low = _mm512_set1_epi64(UINT32_MAX);
    for (uint64_t id = lane_take(objects); id < objects; id = lane_take(objects))
    {
        uint64_t* meanings = literals->meanings[id];
        const uint32_t count = literals->foreign->objects[id].first_global;
        for (uint32_t first = 0; meanings != 0 && first < count; first += 8)
        {
            const __mmask8 lanes = (__mmask8)_bzhi_u32(0xff, count - first < 8 ? count - first : 8);
            const __m512i found = _mm512_maskz_loadu_epi64(lanes, meanings + first);
            const __mmask8 linked = _mm512_mask_cmpeq_epi64_mask(lanes, _mm512_srli_epi64(found, BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT), _mm512_set1_epi64(BUSTER_EXECUTABLE_DEBUG_SYMBOL));
            const __m512i symbols = _mm512_and_si512(found, low);
            const __m512i words = _mm512_mask_i64gather_epi64(_mm512_setzero_si512(), linked, _mm512_srli_epi64(symbols, 6), literals->own_symbols, sizeof(uint64_t));
            const __m512i bits = _mm512_sllv_epi64(_mm512_set1_epi64(1), _mm512_and_si512(symbols, _mm512_set1_epi64(63)));
            for (uint32_t hits = _mm512_mask_test_epi64_mask(linked, words, bits); hits != 0; hits &= hits - 1)
            {
                uint64_t* meaning = &meanings[first + (uint32_t)__builtin_ctz(hits)];
                const uint64_t map = literals->first_map + literals->sections_of[link->symbols.atom[(uint32_t)*meaning]] - 1;
                *meaning = BUSTER_EXECUTABLE_DEBUG_STRING << BUSTER_EXECUTABLE_DEBUG_CLASS_SHIFT | map << BUSTER_EXECUTABLE_DEBUG_STRING_SHIFT;
            }
        }
    }
}

// Lane 0, for the symbols and references that a map can't say: each one's section's bytes after its pool's strings, and
// the symbol, or the reference's addend, to its place there.
static void foreign_literals_whole(ForeignLiterals* literals)
{
    Link* link = &literals->converted->link;
    uint64_t* bases = BUSTER_ARENA_PUSH_ARRAY(literals->arena, uint64_t, literals->section_count);
    literals->error = bases != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
    if (bases != 0)
    {
        memset(bases, 0xff, literals->section_count * sizeof(*bases));
    }
    for (uint32_t lane = 0; bases != 0 && lane < lane_count(); lane += 1)
    {
        const ForeignLiteralLane* theirs = &literals->lanes[lane];
        for (uint32_t i = 0; i < theirs->odd_symbol_count; i += 1)
        {
            bases[literals->sections_of[link->symbols.atom[theirs->odd_symbols[i]]] - 1] = 0;
        }
        for (uint32_t i = 0; i < theirs->odd_fixup_count; i += 1)
        {
            bases[literals->sections_of[link->symbols.atom[link->fixups.target[theirs->odd_fixups[i]]]] - 1] = 0;
        }
    }
    for (uint32_t pool = 0; literals->error == FOREIGN_LINK_ERROR_NONE && pool < BUSTER_FOREIGN_LITERAL_POOLS; pool += 1)
    {
        ForeignDebugStringPool* strings = literals->pools[pool];
        const uint64_t mask = (1ull << foreign_literals_alignment_log2(pool)) - 1;
        const uint32_t begin = literals->pool_begin[pool];
        const uint32_t end = literals->pool_begin[pool + 1];
        uint64_t bytes = strings != 0 ? strings->merged_bytes : 0;
        for (uint32_t s = begin; s < end; s += 1)
        {
            if (bases[s] == 0)
            {
                bases[s] = (bytes + mask) & ~mask;
                bytes = bases[s] + literals->sections[s].size;
                literals->whole_count += 1;
            }
        }
        if (strings != 0 && bytes != strings->merged_bytes)
        {
            uint8_t* grown = bytes < BUSTER_FOREIGN_LITERAL_LIMIT ? arena_push(literals->arena, bytes, 1) : 0;
            literals->error = grown != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
            if (grown != 0)
            {
                memset(grown, 0, bytes);
                memcpy(grown, strings->merged, strings->merged_bytes);
                for (uint32_t s = begin; s < end; s += 1)
                {
                    if (bases[s] != UINT64_MAX)
                    {
                        memcpy(grown + bases[s], literals->sections[s].bytes, literals->sections[s].size);
                    }
                }
                literals->merged_bytes += bytes - strings->merged_bytes;
                strings->merged = grown;
                strings->merged_bytes = bytes;
            }
        }
    }
    for (uint32_t lane = 0; literals->error == FOREIGN_LINK_ERROR_NONE && lane < lane_count(); lane += 1)
    {
        const ForeignLiteralLane* theirs = &literals->lanes[lane];
        for (uint32_t i = 0; i < theirs->odd_symbol_count; i += 1)
        {
            const SymbolId symbol = theirs->odd_symbols[i];
            const uint32_t s = literals->sections_of[link->symbols.atom[symbol]] - 1;
            link->symbols.value[symbol] += bases[s];
            link->symbols.atom[symbol] = literals->homes[s];
        }
        for (uint32_t i = 0; literals->error == FOREIGN_LINK_ERROR_NONE && i < theirs->odd_fixup_count; i += 1)
        {
            const FixupId fixup = theirs->odd_fixups[i];
            const uint32_t s = literals->sections_of[link->symbols.atom[link->fixups.target[fixup]]] - 1;
            const int64_t addend = link_fixup_addend(link, fixup) + (int64_t)bases[s] - (int64_t)literals->firsts[s];
            if (addend == (int32_t)addend)
            {
                link->fixups.addend[fixup] = (int32_t)addend;
                link->fixups.kind[fixup] &= BUSTER_LINK_FIXUP_KIND;
            }
            else if ((link->fixups.kind[fixup] & BUSTER_LINK_FIXUP_WIDE) != 0)
            {
                link->fixups.wide_addends[(uint32_t)link->fixups.addend[fixup]] = addend;
            }
            else
            {
                literals->error = FOREIGN_LINK_ERROR_CAPACITY;
            }
        }
    }
}

// Lane 0, last: the pools' bytes in their first sections' atoms and the others empty, the sections' own symbols at their
// first strings, and the maps after the debug sections' own.
static void foreign_literals_commit(ForeignLiterals* literals)
{
    Link* link = &literals->converted->link;
    ExecutableDebugSections* debug = &literals->converted->debug;
    for (uint32_t lane = 0; lane < lane_count(); lane += 1)
    {
        const ForeignLiteralLane* theirs = &literals->lanes[lane];
        for (uint32_t i = 0; i < theirs->section_count; i += 1)
        {
            const SymbolId symbol = theirs->sections[i];
            const uint32_t s = literals->sections_of[link->symbols.atom[symbol]] - 1;
            link->symbols.atom[symbol] = literals->homes[s];
            link->symbols.value[symbol] = literals->firsts[s];
            literals->maps[s].symbol = symbol;
            literals->maps[s].symbol_place = literals->firsts[s];
        }
    }
    for (uint32_t pool = 0; pool < BUSTER_FOREIGN_LITERAL_POOLS; pool += 1)
    {
        for (uint32_t s = literals->pool_begin[pool]; s < literals->pool_begin[pool + 1]; s += 1)
        {
            const AtomId atom = literals->atoms[s];
            const bool home = s == literals->pool_begin[pool];
            link->atoms.size[atom] = home ? literals->pools[pool]->merged_bytes : 0;
            link->atoms.bytes[atom] = home ? literals->pools[pool]->merged : 0;
            link->atoms.alignment_log2[atom] = home ? (uint8_t)foreign_literals_alignment_log2(pool) : 0;
            link->atoms.class[atom] = BUSTER_LINK_CLASS_STRINGS;
            // The pool is no unit's own: link_check takes another unit's reference to one of the class.
            link->atoms.unit[atom] = 0;
        }
    }
    if (literals->meanings != 0)
    {
        const uint32_t count = literals->first_map + literals->section_count;
        ExecutableDebugStrings* maps = BUSTER_ARENA_PUSH_ARRAY(literals->arena, ExecutableDebugStrings, count);
        literals->error = maps != 0 ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY;
        if (maps != 0)
        {
            if (literals->first_map != 0)
            {
                memcpy(maps, debug->strings, literals->first_map * sizeof(*maps));
            }
            memcpy(maps + literals->first_map, literals->maps, literals->section_count * sizeof(*maps));
            debug->strings = maps;
            debug->string_count = count;
        }
    }
}

// A lane's part of the merge (see the file's comment). On a failure, which lane 0 reads in literals->error after the
// round, the link can't be written.
static void foreign_literals_lane(ForeignLiterals* literals)
{
    const uint32_t lane = lane_index();
    ForeignLiteralLane* mine = &literals->lanes[lane];
    // The lane's lists of a phase in arenas of its own, one a list.
    Scratch first = scratch_begin(literals->arena);
    foreign_literals_select(literals, mine, first.arena);
    bool more = foreign_literals_proceed(literals);
    if (more && lane == 0)
    {
        foreign_literals_plan(literals);
    }
    more = more && foreign_literals_proceed(literals) && lane_broadcast(literals->section_count, 0) != 0;
    // The kernel takes both of a thread's arenas.
    scratch_end(first);
    for (uint32_t pool = 0; more && foreign_literals_bytes(pool); pool += 1)
    {
        if (literals->pools[pool] != 0)
        {
            foreign_debug_strings_merge(literals->pools[pool]);
            more = foreign_debug_string_proceed(literals->pools[pool]);
        }
    }
    more = more && foreign_literals_entries(literals);
    if (lane == 0 && literals->section_count != 0 && literals->error == FOREIGN_LINK_ERROR_NONE)
    {
        foreign_literals_map(literals);
    }
    more = more && foreign_literals_proceed(literals);
    if (more)
    {
        Scratch sections = scratch_begin(literals->arena);
        Scratch odd = scratch_begin(sections.arena);
        foreign_literals_symbols(literals, mine, sections.arena, odd.arena);
        lane_sync();
        // A lane's odd symbols are a list, and its odd references another after it.
        foreign_literals_fixups(literals, mine, odd.arena);
        if (literals->meanings != 0)
        {
            foreign_literals_meanings(literals);
        }
        if (foreign_literals_proceed(literals) && lane == 0)
        {
            uint32_t odd_count = 0;
            for (uint32_t other = 0; other < lane_count(); other += 1)
            {
                odd_count += literals->lanes[other].odd_symbol_count + literals->lanes[other].odd_fixup_count;
            }
            if (odd_count != 0)
            {
                foreign_literals_whole(literals);
            }
            if (literals->error == FOREIGN_LINK_ERROR_NONE)
            {
                foreign_literals_commit(literals);
            }
        }
        lane_sync();
        scratch_end(odd);
        scratch_end(sections);
    }
}

// After a write that moved the link's atoms (ExecutableOptions.atom_places): the merged sections by their atoms' new ids,
// for the daemon, which keeps the merge with the link (#5900).
static void foreign_literals_follow(ForeignLiterals* literals, const AtomId* places)
{
    for (uint32_t s = 0; s < literals->section_count; s += 1)
    {
        literals->sections_of[literals->atoms[s]] = 0;
    }
    for (uint32_t s = 0; s < literals->section_count; s += 1)
    {
        literals->atoms[s] = places[literals->atoms[s]];
        literals->homes[s] = places[literals->homes[s]];
        literals->sections_of[literals->atoms[s]] = s + 1;
    }
}
