// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// What the daemon patches of the sections that a link merges (#5900): .eh_frame, whose CIEs --dedup-unwind pools, and the
// string literals of --merge-strings. The daemon keeps what the link's merges left, an atom's CIEs and the places that its
// FDEs point to (ExecutableCapture.cies), and the literals' maps and pools (ForeignLiterals). An edit is patched where a
// fresh link's merges would leave the same but for the edited bytes, which these functions tell; anything else is linked
// in full:
//   - .eh_frame: the edited unit's CIEs keep their bytes and their fixups, so that a fresh link pools the same ones. The
//     output has the atom's records without the CIEs that went, in runs, and an FDE's CIE pointer is to the place of its
//     CIE's like that stayed.
//   - Literals: a string that changes keeps its length, and so the places of the others in its section; no other section
//     has it, so that its place in the pool is its own; and the pool doesn't have the new one, nor does the edit change
//     another string to it. A fresh link then has the new string where the old one was. A reference to another string of
//     the unit goes through the kept map.
//
// Include after foreign_literals.c and executable.c.
#include <buster/base.h>

// An atom's fixups, by their offsets, as the link has them or an edited object: `count` of them, from `begin`.
typedef struct DaemonFixups DaemonFixups;
struct DaemonFixups
{
    const uint32_t* offsets;
    const SymbolId* targets;
    const int32_t* addends;
    const uint8_t* kinds;
    const int64_t* wide_addends;
    uint32_t begin;
    uint32_t count;
};

static int64_t daemon_fixup_addend(const DaemonFixups* fixups, uint32_t at)
{
    const int32_t addend = fixups->addends[at];
    return (fixups->kinds[at] & BUSTER_LINK_FIXUP_WIDE) != 0 ? fixups->wide_addends[(uint32_t)addend] : addend;
}

// Whether two atoms' fixups with offsets in [from, end) are the same, from places `*one` and `*other` of their columns, which
// move to the first at `end` or past it.
static bool daemon_fixups_equal(const DaemonFixups* old, const DaemonFixups* new, uint64_t from, uint64_t end, uint32_t* one, uint32_t* other)
{
    const uint32_t old_end = old->begin + old->count;
    const uint32_t new_end = new->begin + new->count;
    while (*one < old_end && old->offsets[*one] < from)
    {
        *one += 1;
    }
    while (*other < new_end && new->offsets[*other] < from)
    {
        *other += 1;
    }
    bool result = true;
    bool more = true;
    while (result && more)
    {
        const bool old_more = *one < old_end && old->offsets[*one] < end;
        const bool new_more = *other < new_end && new->offsets[*other] < end;
        more = old_more && new_more;
        result = old_more == new_more;
        if (more)
        {
            result = old->offsets[*one] == new->offsets[*other] && old->targets[*one] == new->targets[*other] &&
                     (old->kinds[*one] & BUSTER_LINK_FIXUP_KIND) == (new->kinds[*other] & BUSTER_LINK_FIXUP_KIND) &&
                     daemon_fixup_addend(old, *one) == daemon_fixup_addend(new, *other);
            *one += 1;
            *other += 1;
        }
    }
    return result;
}

// Whether none of an atom's fixups is to a place in .eh_frame: such an atom keeps its CIEs for them (executable_frame_references).
static bool daemon_references_no_frame(const Link* link, const DaemonFixups* fixups)
{
    bool result = true;
    for (uint32_t f = fixups->begin; result && f < fixups->begin + fixups->count; f += 1)
    {
        result = link->atoms.class[link->symbols.atom[fixups->targets[f]]] != BUSTER_LINK_CLASS_EH_FRAME;
    }
    return result;
}

// Whether an edit of an .eh_frame atom, of the same records before and after (daemon_eh_frame_records_match), leaves its
// CIEs alone: their bytes and their fixups.
static bool daemon_frame_keeps_cies(const uint8_t* old_bytes, const uint8_t* new_bytes, uint64_t size, const DaemonFixups* old, const DaemonFixups* new)
{
    bool result = true;
    uint32_t one = old->begin;
    uint32_t other = new->begin;
    uint64_t at = 0;
    while (result && at + 8 <= size)
    {
        const uint64_t length = executable_load32(new_bytes + at);
        const uint64_t end = length != 0 ? at + 4 + length : size;
        if (length != 0 && executable_load32(new_bytes + at + 4) == 0)
        {
            result = end <= size && memcmp(old_bytes + at, new_bytes + at, end - at) == 0 && daemon_fixups_equal(old, new, at, end, &one, &other);
        }
        at = end;
    }
    return result;
}

// Records of an .eh_frame atom that the output has one after another: `size` bytes of the atom from `from`.
typedef struct DaemonFrameRun DaemonFrameRun;
struct DaemonFrameRun
{
    uint32_t from;
    uint32_t size;
};

// The runs of an .eh_frame atom that lost some of its `cie_count` CIEs to the pool, which the output has from `address` in
// the image, into `runs`, which has room for one more than its CIEs; and each FDE's CIE pointer in `bytes`, the atom's, to
// the place of its CIE, as executable_point_fdes writes it. Returns how many runs, or 0 if the records aren't the ones that the link had.
static uint32_t daemon_frame_runs(const ExecutableCaptureCie* cies, uint32_t cie_count, uint32_t address, uint8_t* bytes, uint64_t size, DaemonFrameRun* runs)
{
    uint32_t count = 0;
    uint32_t next = 0;
    // The run that the walk is in starts at `from`, and `written` bytes of runs are before it.
    uint64_t from = 0;
    uint64_t written = 0;
    uint64_t at = 0;
    bool valid = true;
    while (valid && at + 8 <= size && executable_load32(bytes + at) != 0)
    {
        const uint64_t end = at + 4 + executable_load32(bytes + at);
        const uint32_t distance = executable_load32(bytes + at + 4);
        valid = end <= size;
        if (valid && distance == 0)
        {
            valid = next < cie_count && cies[next].offset == at && cies[next].length == end - at;
            if (valid && cies[next].dropped)
            {
                if (at != from)
                {
                    runs[count] = (DaemonFrameRun){ .from = (uint32_t)from, .size = (uint32_t)(at - from) };
                    count += 1;
                    written += at - from;
                }
                from = end;
            }
            next += 1;
        }
        else if (valid)
        {
            uint32_t cie = 0;
            while (cie < cie_count && cies[cie].offset != at + 4 - distance)
            {
                cie += 1;
            }
            valid = cie < cie_count;
            if (valid)
            {
                const uint32_t pointer = (uint32_t)(address + written + (at + 4 - from)) - cies[cie].place;
                memcpy(bytes + at + 4, &pointer, sizeof(pointer));
            }
        }
        at = end;
    }
    if (valid && from != size)
    {
        runs[count] = (DaemonFrameRun){ .from = (uint32_t)from, .size = (uint32_t)(size - from) };
        count += 1;
    }
    return valid && next == cie_count ? count : 0;
}

// The most strings that a patch changes: each costs two scans of its pool's.
#define BUSTER_LD_MAX_PATCH_STRINGS 64u

// A string that an edit changes: merged section `section`'s, `length` bytes and a NUL, at `place` of the pool, where `bytes`
// go, whose first other letter is `changed`.
typedef struct DaemonString DaemonString;
struct DaemonString
{
    uint32_t section;
    uint32_t place;
    uint32_t length;
    uint32_t changed;
    const uint8_t* bytes;
};

// Adds the strings that merged section `s` has otherwise in `new_bytes` than in `old_bytes`, 64 bytes a compare, to
// `strings`, `*count` of them. False if a string's start or end moves, or they are more than a patch takes.
static bool daemon_changed_strings(const ForeignLiterals* literals, uint32_t s, const uint8_t* old_bytes, const uint8_t* new_bytes, DaemonString* strings, uint32_t* count)
{
    const uint64_t size = literals->sections[s].size;
    bool result = true;
    // Past the last string added.
    uint64_t done = 0;
    for (uint64_t at = 0; result && at < size; at += 64)
    {
        const __mmask64 lanes = _bzhi_u64(~0ull, size - at < 64 ? (uint32_t)(size - at) : 64);
        const __m512i old = _mm512_maskz_loadu_epi8(lanes, old_bytes + at);
        const __m512i new = _mm512_maskz_loadu_epi8(lanes, new_bytes + at);
        result = _mm512_mask_testn_epi8_mask(lanes, old, old) == _mm512_mask_testn_epi8_mask(lanes, new, new);
        for (uint64_t changed = _mm512_mask_cmpneq_epi8_mask(lanes, old, new); result && changed != 0; changed &= changed - 1)
        {
            const uint64_t byte = at + (uint64_t)__builtin_ctzll(changed);
            if (byte >= done)
            {
                const uint8_t* before = memrchr(new_bytes, 0, byte);
                const uint64_t start = before != 0 ? (uint64_t)(before - new_bytes) + 1 : 0;
                const uint8_t* end = memchr(new_bytes + byte, 0, size - byte);
                result = end != 0 && *count < BUSTER_LD_MAX_PATCH_STRINGS;
                if (result)
                {
                    bool started = false;
                    done = (uint64_t)(end - new_bytes) + 1;
                    strings[*count] = (DaemonString){
                        .section = s,
                        .place = foreign_literals_place(literals, s, new_bytes, (uint32_t)start, &started),
                        .length = (uint32_t)(done - 1 - start),
                        .changed = (uint32_t)(byte - start),
                        .bytes = new_bytes + start,
                    };
                    *count += 1;
                }
            }
        }
    }
    return result;
}

// The pool of merged section `s`: its sections' alignment.
static uint32_t daemon_literal_pool(const ForeignLiterals* literals, uint32_t s)
{
    uint32_t pool = 0;
    while (s >= literals->pool_begin[pool + 1])
    {
        pool += 1;
    }
    return pool;
}

// How many of `count` words of maps, strings or not, have `place` as a string's, 16 a compare.
static uint64_t daemon_count_places(const uint32_t* strings, uint64_t count, uint32_t place)
{
    const __m512i wanted = _mm512_set1_epi32((int32_t)place);
    const __m512i mask = _mm512_set1_epi32((int32_t)BUSTER_EXECUTABLE_DEBUG_STRING_COMPACT_MASK);
    uint64_t result = 0;
    for (uint64_t i = 0; i < count; i += 16)
    {
        const __mmask16 lanes = (__mmask16)_bzhi_u32(0xffff, count - i < 16 ? (uint32_t)(count - i) : 16);
        const __m512i group = _mm512_maskz_loadu_epi32(lanes, strings + i);
        result += (uint64_t)__builtin_popcount(_mm512_mask_cmpeq_epi32_mask(lanes, _mm512_and_si512(group, mask), wanted));
    }
    return result;
}

// Whether a single string of the pool's sections is at `place`, where one is. The sections' maps are one after another in
// the link's arena, so all of them are read as one, without their sections, which 512 objects make many of. What is
// between two maps, zeros, may look like another string, which only a count by sections tells. False for a pool whose
// places need wide maps, of 32 MB or more, whose edits are linked in full.
static bool daemon_string_is_alone(const ForeignLiterals* literals, uint32_t pool, uint32_t place)
{
    const uint32_t first = literals->pool_begin[pool];
    const uint32_t last = literals->pool_begin[pool + 1] - 1;
    const uint32_t* begin = literals->maps[first].compact_strings;
    const uint32_t* end = literals->maps[last].compact_strings;
    const bool compact = begin != 0 && end >= begin;
    uint64_t found = compact ? daemon_count_places(begin, (uint64_t)(end - begin) + literals->sections[last].count, place) : 0;
    if (found > 1)
    {
        found = 0;
        for (uint32_t s = first; s <= last; s += 1)
        {
            found += daemon_count_places(literals->maps[s].compact_strings, literals->sections[s].count, place);
        }
    }
    return found == 1;
}

// Whether a pool's `size` bytes have the string that `string` changes to: of 64 places at a time, those after a NUL whose
// string ends where it would and has the letter that changed there, and of these the ones with all its letters. Many of a
// program's strings begin, end and are as long alike, but rarely have that letter in its place, so that few blocks of 64
// take the branch: 123,000 cycles for the 1.7 MB pool of 512 objects, where the first and the last letter took 610,000.
static bool daemon_pool_has(const uint8_t* pool, uint64_t size, const DaemonString* string)
{
    const uint8_t* bytes = string->bytes;
    const uint32_t length = string->length;
    const __m512i letter = _mm512_set1_epi8((int8_t)bytes[string->changed]);
    bool result = size > length && memcmp(pool, bytes, (uint64_t)length + 1) == 0;
    for (uint64_t at = 1; !result && at + length < size; at += 64)
    {
        const uint64_t left = size - length - at;
        const __mmask64 lanes = _bzhi_u64(~0ull, left < 64 ? (uint32_t)left : 64);
        const __m512i before = _mm512_maskz_loadu_epi8(lanes, pool + at - 1);
        const __m512i after = _mm512_maskz_loadu_epi8(lanes, pool + at + length);
        const __m512i changed = _mm512_maskz_loadu_epi8(lanes, pool + at + string->changed);
        uint64_t starts = _mm512_mask_testn_epi8_mask(lanes, before, before) & _mm512_mask_testn_epi8_mask(lanes, after, after) & _mm512_mask_cmpeq_epi8_mask(lanes, changed, letter);
        for (uint32_t i = 0; starts != 0 && i < length; i += 1)
        {
            starts = _mm512_mask_cmpeq_epi8_mask(starts, _mm512_maskz_loadu_epi8(lanes, pool + at + i), _mm512_set1_epi8((int8_t)bytes[i]));
        }
        result = starts != 0;
    }
    return result;
}

// Whether the strings that an edit changes, `count` of them, take their old ones' places in a fresh link (see the file's
// comment). A pool followed by whole sections (foreign_literals_whole) has a string's bytes twice, and is linked in full.
static bool daemon_strings_stay(const ForeignLiterals* literals, const DaemonString* strings, uint32_t count)
{
    bool result = count == 0 || literals->whole_count == 0;
    for (uint32_t i = 0; result && i < count; i += 1)
    {
        const DaemonString* string = &strings[i];
        const uint32_t pool = daemon_literal_pool(literals, string->section);
        const ForeignDebugStringPool* merged = literals->pools[pool];
        result = daemon_string_is_alone(literals, pool, string->place) && !daemon_pool_has(merged->merged, merged->merged_bytes, string);
        for (uint32_t j = 0; result && j < i; j += 1)
        {
            const bool same = strings[j].length == string->length && memcmp(strings[j].bytes, string->bytes, string->length) == 0;
            result = !same || daemon_literal_pool(literals, strings[j].section) != pool;
        }
    }
    return result;
}

// Gives back the pages of [from, from + size) that are whole, for memory that is only read again after a write. Returns
// their bytes.
static uint64_t daemon_drop_pages(void* from, uint64_t size)
{
    const uintptr_t page = (uintptr_t)sysconf(_SC_PAGESIZE);
    const uintptr_t begin = ((uintptr_t)from + page - 1) & ~(page - 1);
    const uintptr_t end = ((uintptr_t)from + size) & ~(page - 1);
    const uint64_t whole = end > begin ? end - begin : 0;
    return whole != 0 && madvise((void*)begin, whole, MADV_DONTNEED) == 0 ? whole : 0;
}

// Gives back the memory of a kept link's merge that no patch reads, the tables that several lanes found equal strings by,
// which are in the link's arena: 12 bytes a slot, more than the pools and the maps. Returns its bytes.
static uint64_t daemon_drop_tables(ForeignLiterals* literals)
{
    uint64_t result = 0;
    for (uint32_t p = 0; p < BUSTER_FOREIGN_LITERAL_POOLS; p += 1)
    {
        ForeignDebugStringPool* pool = literals->pools[p];
        if (pool != 0 && pool->table != 0)
        {
            result += daemon_drop_pages(pool->table, (pool->mask + 1) * sizeof(*pool->table)) + daemon_drop_pages(pool->hashes, (pool->mask + 1) * sizeof(*pool->hashes));
            pool->table = 0;
            pool->hashes = 0;
            pool->slot_places = 0;
        }
    }
    return result;
}
