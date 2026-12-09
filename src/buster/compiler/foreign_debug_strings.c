// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Foreign objects' debug strings merged (#4273): the selected objects' sections of strings of a kind (.debug_str,
// .debug_line_str: SHF_MERGE | SHF_STRINGS of one-byte characters, as compilers emit them) become one block of the
// output section in which each distinct string is once, as GNU ld and lld write them, where their concatenation had a
// copy an object: 328 MB of .debug_str against 12 MB for #4273's 128 C++ objects. A string is the bytes from a
// section's start, or from after a NUL, to the next NUL (lld's pieces); the block has each distinct string where its
// first occurrence in link order (object, then offset) puts it, after the distinct strings before that one, so the
// bytes don't depend on the lanes or on the table. (A kind's one section alone isn't read: foreign_debug_plan keeps it
// whole.) A reference into such a section goes through the section's map (ExecutableDebugStrings), which the writer
// reads as it applies the relocations: each string's start and its place in the output, and for each 128 bytes of the
// section the strings that start before them.
//
// The lanes share a kind's sections by their bytes, in link order:
//   1. Each lane reads its sections once, a tile of 32 KB at a time, so that what it reads stays in its caches for all
//      it does with it: the tile's strings' starts from its NULs, 64 bytes a compare and a compress of their bytes'
//      numbers; then each string hashed (two AES rounds a 64 bytes) and put in the table, 32 at a time, their slots and
//      then the strings they hold asked for ahead. A slot is a 64-bit word, a tag of the hash and the occurrence that
//      holds it (section and offset), taken from empty by a compare and swap; a slot with the string's tag and bytes
//      is the string's, and keeps the smallest occurrence of those that reach it. A slot never empties and holds one
//      string for good, so a string has one slot whatever the lanes' order. An occurrence that took its slot, at the
//      time, is a candidate.
//      The table starts at an estimate of the distinct strings and is kept under half full: a lane reserves a tile's
//      insertions before it makes them, and one that can't asks for a larger table and stops before the tile. The
//      others stop at their next tile; lane 0 makes a table of four times the slots, moves the words by their hashes,
//      half of each kept a slot, and leaves each old slot's new one, by which every lane moves the slots it has
//      recorded; and the lanes go on.
//   2. The candidates that still hold their slots are the first occurrences: their bytes are counted a section, lane 0
//      places the sections' kept strings one after another, and each lane copies its own into the block and leaves
//      each string's place at its slot.
//   3. Each string's place from its slot, beside its start: the map's strings.
// On the calling thread (the conversion without lanes) the same passes run as a group of one. Reading the sections
// twice, once for the hashes and a count of the distinct ones to size the table by and once to insert them, took 42
// and 44 ms on one core of the 9700X for #4273's 333 MB, where the strings' bytes came from memory both times. And a
// map of the starts as a bit a byte, with the strings before each 64 bytes, was 63 MB to write for them, and three
// reads from memory for a reference, where this one is 36 MB and two.
//
// foreign_debug.c includes this file.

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
    uint32_t count;
    // Where the section's kept strings start in the block, and their bytes.
    uint64_t kept_base;
    uint64_t kept_bytes;
};

// An occurrence that took its string's slot: string `ordinal` of section `section` of the pool, `length` bytes and a
// NUL from `start`.
typedef struct ForeignDebugStringCandidate ForeignDebugStringCandidate;
struct ForeignDebugStringCandidate
{
    uint32_t section;
    uint32_t ordinal;
    uint32_t start;
    uint32_t length;
};

#define BUSTER_FOREIGN_DEBUG_STRING_BATCH 32
// A tile's 64 bytes: 32 KB of a section, a whole number of the map's buckets.
#define BUSTER_FOREIGN_DEBUG_STRING_TILE 512
// A slot's word: the hash's top bits as a tag, never zero, then the occurrence: its section's index in the pool and its
// offset, which order the occurrences as the link has them.
#define BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT 52
#define BUSTER_FOREIGN_DEBUG_STRING_SECTION_BITS 20
#define BUSTER_FOREIGN_DEBUG_STRING_OCCURRENCE_MASK ((1ull << BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT) - 1)
// The most sections a kind's pool takes: a slot's word has that many bits for one.
#define BUSTER_FOREIGN_DEBUG_STRING_SECTIONS (1u << BUSTER_FOREIGN_DEBUG_STRING_SECTION_BITS)
// The most slots a table has: a slot's index is gathered by as a signed 32-bit one.
#define BUSTER_FOREIGN_DEBUG_STRING_SLOTS (1ull << 31)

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
    // For a test: the table's first slots (0: by the sections' bytes).
    uint64_t first_capacity;
    // The table: its words, each slot's hash's low half (its first holder's to write: where a larger table has the
    // slot's word), and its mask.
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
    uint32_t grow;
    uint32_t unfinished;
    uint32_t stop;
};

// The hash of `length` bytes at `bytes`, none past them read: each 64 bytes whitened and through two AES rounds at once,
// the four lanes folded into one, and the chunks chained by a round each.
static uint64_t foreign_debug_string_hash(const uint8_t* bytes, uint64_t length)
{
    const __m128i key0 = _mm_set_epi64x(0x243f6a8885a308d3ll, 0x13198a2e03707344ll);
    const __m128i key1 = _mm_set_epi64x(0x452821e638d01377ll, 0x082efa98ec4e6c89ll);
    __m128i state = _mm_cvtsi64_si128((long long)length);
    if (length <= 16)
    {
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
        state = _mm_aesenc_si128(state, key1);
    }
    else
    {
        const __m512i secret = _mm512_set_epi64((long long)0x9e3779b97f4a7c15ull, 0x3c6ef372fe94f82bll, 0x1f83d9abfb41bd6bll, 0x5be0cd19137e2179ll, 0x243f6a8885a308d3ll,
                                                0x13198a2e03707344ll, 0x452821e638d01377ll, 0x082efa98ec4e6c89ll);
        __m512i acc = _mm512_xor_si512(secret, _mm512_set1_epi64((long long)length));
        uint64_t at = 0;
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
        state = _mm_aesenc_si128(state, key1);
    }
    return (uint64_t)_mm_cvtsi128_si64(state) ^ (uint64_t)_mm_extract_epi64(state, 1);
}

// Whether the `length` bytes and their NUL at `mine` are the string that occurrence `word` of the pool holds.
static bool foreign_debug_string_same(const ForeignDebugStringPool* pool, const uint8_t* mine, uint64_t length, uint64_t word)
{
    const ForeignDebugStringSection* other = &pool->sections[(word >> 32) & (BUSTER_FOREIGN_DEBUG_STRING_SECTIONS - 1)];
    const uint64_t offset = word & UINT32_MAX;
    // A string that the other section has no room for isn't it, and none of its bytes past its section is read.
    const uint64_t total = length + 1;
    bool result = other->size - offset > length;
    const uint8_t* theirs = other->bytes + offset;
    if (result && total <= 64)
    {
        const __mmask64 loaded = _bzhi_u64(~0ull, (uint32_t)total);
        result = _mm512_mask_cmpneq_epi8_mask(loaded, _mm512_maskz_loadu_epi8(loaded, mine), _mm512_maskz_loadu_epi8(loaded, theirs)) == 0;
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

// Where a lane is in pass 1, which it leaves for a larger table and comes back to: the section of its range and the
// tile of it that comes next (its first 64 bytes), whether that tile's starts are found already, and the section's state
// between tiles: the carry of the starts (a NUL at a word's end), the strings found, and those put in the table. Then
// its strings' and candidates' arenas, and its candidates.
typedef struct ForeignDebugStringLane ForeignDebugStringLane;
struct ForeignDebugStringLane
{
    uint64_t section;
    uint64_t word;
    bool tokenized;
    uint64_t carry;
    uint32_t found;
    uint32_t done;
    uint64_t budget_cache;
    uint64_t inserted_cache;
    Arena* strings;
    Arena* arena;
    ForeignDebugStringCandidate* candidates;
    uint64_t candidate_count;
};

// A batch of a section's strings into the table: strings `lane->done` on of section `index` of the pool, `count` of
// them, each to the next one's start, the last to `stop`. Each is hashed and its slot asked for; then the string each
// slot holds; then each is given its slot, which goes beside its start. Returns how many took an empty slot.
static uint32_t foreign_debug_string_insert(ForeignDebugStringPool* pool, ForeignDebugStringLane* lane, uint32_t index, uint32_t count, uint32_t stop)
{
    ForeignDebugStringSection* section = &pool->sections[index];
    uint64_t* table = pool->table;
    const uint64_t mask = pool->mask;
    const uint8_t* bytes = section->bytes;
    uint64_t* found = section->found + lane->done;
    uint32_t starts[BUSTER_FOREIGN_DEBUG_STRING_BATCH + 1];
    uint64_t hashes[BUSTER_FOREIGN_DEBUG_STRING_BATCH];
    uint64_t probed[BUSTER_FOREIGN_DEBUG_STRING_BATCH];
    uint32_t inserted = 0;
    for (uint32_t k = 0; k < count; k += 1)
    {
        starts[k] = (uint32_t)(found[k] >> 32);
    }
    starts[count] = stop;
    for (uint32_t k = 0; k < count; k += 1)
    {
        hashes[k] = foreign_debug_string_hash(bytes + starts[k], starts[k + 1] - starts[k] - 1);
        _mm_prefetch((const char*)&table[hashes[k] & mask], _MM_HINT_T0);
    }
    for (uint32_t k = 0; k < count; k += 1)
    {
        const uint64_t word = __atomic_load_n(&table[hashes[k] & mask], __ATOMIC_RELAXED);
        probed[k] = word;
        if (word != 0)
        {
            const ForeignDebugStringSection* other = &pool->sections[(word >> 32) & (BUSTER_FOREIGN_DEBUG_STRING_SECTIONS - 1)];
            const char* theirs = (const char*)other->bytes + (word & UINT32_MAX);
            _mm_prefetch(theirs, _MM_HINT_T0);
            if (starts[k + 1] - starts[k] > 64)
            {
                _mm_prefetch(theirs + 64, _MM_HINT_T0);
            }
            if (starts[k + 1] - starts[k] > 128)
            {
                _mm_prefetch(theirs + 128, _MM_HINT_T0);
            }
        }
    }
    for (uint32_t k = 0; k < count; k += 1)
    {
        const uint64_t hash = hashes[k];
        const uint64_t length = starts[k + 1] - starts[k] - 1;
        const uint64_t tag = ((hash >> BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT) | 1) << BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT;
        const uint64_t me = tag | (uint64_t)index << 32 | starts[k];
        uint64_t slot = hash & mask;
        bool placed = false;
        bool won = false;
        const uint64_t initial = probed[k];
        if (initial != 0 && (initial >> BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT) == (me >> BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT) &&
            foreign_debug_string_same(pool, bytes + starts[k], length, initial))
        {
            if (me < initial)
            {
                uint64_t word = __atomic_load_n(&table[slot], __ATOMIC_RELAXED);
                while (me < word && !won)
                {
                    won = __atomic_compare_exchange_n(&table[slot], &word, me, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
                }
            }
            placed = true;
        }
        while (!placed)
        {
            uint64_t word = __atomic_load_n(&table[slot], __ATOMIC_RELAXED);
            if (word == 0 && __atomic_compare_exchange_n(&table[slot], &word, me, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            {
                // The slot's hash is its first holder's to write, and nothing reads it before the lanes next meet.
                pool->hashes[slot] = (uint32_t)hash;
                inserted += 1;
                placed = true;
                won = true;
            }
            // `word` is the slot's, which another lane may have just taken.
            if (!placed && word >> BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT == me >> BUSTER_FOREIGN_DEBUG_STRING_TAG_SHIFT && foreign_debug_string_same(pool, bytes + starts[k], length, word))
            {
                // The string's slot keeps its smallest occurrence.
                while (me < word && !won)
                {
                    won = __atomic_compare_exchange_n(&table[slot], &word, me, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
                }
                placed = true;
            }
            slot = placed ? slot : (slot + 1) & mask;
        }
        found[k] = (uint64_t)starts[k] << 32 | slot;
        if (won)
        {
            lane->candidates[lane->candidate_count] = (ForeignDebugStringCandidate){ .section = index, .ordinal = lane->done + k, .start = starts[k], .length = (uint32_t)length };
            lane->candidate_count += 1;
        }
    }
    lane->done += count;
    return inserted;
}

// A lane's failure, which stops the pass: the arena's (`memory`), or section `index`'s.
static void foreign_debug_string_lane_fail(ForeignDebugStringPool* pool, uint32_t index, bool memory)
{
    const uint32_t lane = lane_index();
    if (pool->failed_section[lane] == UINT32_MAX)
    {
        pool->failed_section[lane] = index;
        pool->failed_memory[lane] = memory ? 1 : 0;
    }
    __atomic_store_n(&pool->stop, 1, __ATOMIC_RELAXED);
}

// Pass 1 for a lane, from where it is to the end of its sections [..., `end`) advancing by `step`, or to a tile it
// can't reserve the insertions of, or that follows another lane's request for a larger table: then it returns false,
// to come back.
static bool foreign_debug_string_work(ForeignDebugStringPool* pool, ForeignDebugStringLane* lane, uint64_t end, uint64_t step, uint32_t lanes)
{
    bool paused = false;
    while (!paused && lane->section < end && __atomic_load_n(&pool->stop, __ATOMIC_RELAXED) == 0)
    {
        const uint32_t index = (uint32_t)lane->section;
        ForeignDebugStringSection* section = &pool->sections[index];
        const uint8_t* bytes = section->bytes;
        const uint64_t size = section->size;
        const uint64_t words = (size + 63) / 64;
        const uint64_t tile_end = lane->word + BUSTER_FOREIGN_DEBUG_STRING_TILE < words ? lane->word + BUSTER_FOREIGN_DEBUG_STRING_TILE : words;
        if (!lane->tokenized)
        {
            // The tile's strings' starts, after the section's others in the lane's scratch: room for one a byte, and
            // for the eight that a word's are written as.
            uint32_t* index_entries = section->index;
            uint64_t* room = BUSTER_ARENA_PUSH_ARRAY(lane->strings, uint64_t, (tile_end - lane->word) * 64 + 8);
            section->found = lane->word == 0 ? room : section->found;
            uint32_t found = lane->found;
            if (room != 0)
            {
                uint64_t* starts_out = section->found;
                uint64_t carry = lane->word == 0 ? 1 : lane->carry;
                const __m512i numbers = _mm512_set_epi8(63, 62, 61, 60, 59, 58, 57, 56, 55, 54, 53, 52, 51, 50, 49, 48, 47, 46, 45, 44, 43, 42, 41, 40, 39, 38, 37, 36, 35, 34, 33, 32,
                                                        31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
                for (uint64_t w = lane->word; w < tile_end; w += 1)
                {
                    // Every word but a section's last is whole.
                    const uint64_t left = size - w * 64;
                    const __mmask64 loaded = left >= 64 ? ~0ull : _bzhi_u64(~0ull, (uint32_t)left);
                    const __m512i block = left >= 64 ? _mm512_loadu_si512(bytes + w * 64) : _mm512_maskz_loadu_epi8(loaded, bytes + w * 64);
                    const uint64_t nuls = _mm512_mask_testn_epi8_mask(loaded, block, block);
                    // A string starts after each NUL, and at the section's start.
                    const uint64_t starts = ((nuls << 1) | carry) & loaded;
                    carry = nuls >> 63;
                    // The strings before each bucket, a bucket two words.
                    if ((w & 1) == 0)
                    {
                        index_entries[w / 2] = found;
                    }
                    const uint32_t count = (uint32_t)__builtin_popcountll(starts);
                    if (__builtin_expect(count <= 8, 1))
                    {
                        const __m512i packed = _mm512_maskz_compress_epi8(starts, numbers);
                        const __m512i first = _mm512_add_epi64(_mm512_cvtepu8_epi64(_mm512_castsi512_si128(packed)), _mm512_set1_epi64((long long)(w * 64)));
                        _mm512_storeu_si512(starts_out + found, _mm512_slli_epi64(first, 32));
                    }
                    else
                    {
                        uint32_t at = found;
                        for (uint64_t bits = starts; bits != 0; bits &= bits - 1)
                        {
                            starts_out[at] = (w * 64 + (uint64_t)__builtin_ctzll(bits)) << 32;
                            at += 1;
                        }
                    }
                    found += count;
                }
                lane->carry = carry;
                lane->found = found;
                lane->tokenized = true;
                // The room past the starts found goes back: the next tile's follow them.
                arena_pop_to(lane->strings, (uint64_t)((uint8_t*)(starts_out + found) - lane->strings->base));
            }
            else
            {
                foreign_debug_string_lane_fail(pool, index, true);
            }
        }
        // The tile's insertions reserved: the strings found (a section's first starts it) but the last, whose end the
        // next tile has; at the section's end the last too, which ends there, at a NUL: one without is refused, as lld
        // refuses it.
        const bool last = tile_end == words;
        const bool terminated = last && bytes[size - 1] == 0;
        const uint32_t target = !lane->tokenized ? lane->done : terminated ? lane->found : lane->found - 1;
        const uint64_t need = target - lane->done;
        bool reserved = lane->tokenized && __atomic_load_n(&pool->stop, __ATOMIC_RELAXED) == 0 && __atomic_load_n(&pool->grow, __ATOMIC_RELAXED) == 0;
        if (reserved && need > lane->budget_cache)
        {
            const uint64_t deficit = need - lane->budget_cache;
            uint64_t cur = __atomic_load_n(&pool->budget, __ATOMIC_RELAXED);
            for (;;)
            {
                const uint64_t room = pool->first_capacity == 0 ? cur / (4 * (uint64_t)lanes) : 0;
                const uint64_t cap = room > 4096 ? 4096 : room;
                const uint64_t grab = cap > deficit ? cap : deficit;
                const uint64_t take = cur >= grab ? grab : (cur >= deficit ? cur : 0);
                if (take == 0)
                {
                    __atomic_fetch_max(&pool->wanted, need, __ATOMIC_RELAXED);
                    __atomic_store_n(&pool->grow, 1, __ATOMIC_RELAXED);
                    reserved = false;
                    break;
                }
                if (__atomic_compare_exchange_n(&pool->budget, &cur, cur - take, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                {
                    lane->budget_cache += take;
                    break;
                }
            }
        }
        // A lane without its insertions comes back for them, unless one failed, which ends the pass.
        paused = !reserved && __atomic_load_n(&pool->stop, __ATOMIC_RELAXED) == 0;
        ForeignDebugStringCandidate* room = reserved ? BUSTER_ARENA_PUSH_ARRAY(lane->arena, ForeignDebugStringCandidate, need + 1) : 0;
        if (reserved && room == 0)
        {
            foreign_debug_string_lane_fail(pool, index, true);
            reserved = false;
        }
        if (reserved)
        {
            lane->candidates = lane->candidates == 0 ? room : lane->candidates;
            uint64_t inserted = 0;
            while (lane->done < target)
            {
                const uint32_t count = target - lane->done < BUSTER_FOREIGN_DEBUG_STRING_BATCH ? target - lane->done : BUSTER_FOREIGN_DEBUG_STRING_BATCH;
                const uint32_t stop = lane->done + count < lane->found ? (uint32_t)(section->found[lane->done + count] >> 32) : (uint32_t)size;
                inserted += foreign_debug_string_insert(pool, lane, index, count, stop);
            }
            // The candidates' room past the ones the tile made goes back, so that the lane's are one array; and so do
            // the insertions reserved that weren't made.
            arena_pop_to(lane->arena, (uint64_t)((uint8_t*)(lane->candidates + lane->candidate_count) - lane->arena->base));
            lane->budget_cache -= inserted;
            lane->inserted_cache += inserted;
            lane->tokenized = false;
            lane->word = tile_end;
            if (last)
            {
                // The map's index ends with the section's count.
                section->index[(words + 1) / 2] = lane->found;
                section->count = lane->found;
                if (!terminated)
                {
                    foreign_debug_string_lane_fail(pool, index, false);
                }
                lane->section += step;
                lane->word = 0;
                lane->found = 0;
                lane->done = 0;
            }
        }
    }
    if (lane->budget_cache != 0)
    {
        __atomic_fetch_add(&pool->budget, lane->budget_cache, __ATOMIC_RELAXED);
        lane->budget_cache = 0;
    }
    if (lane->inserted_cache != 0)
    {
        __atomic_fetch_add(&pool->inserted, lane->inserted_cache, __ATOMIC_RELAXED);
        lane->inserted_cache = 0;
    }
    return !paused;
}

// The first power of two of at least `wanted` slots, to the most a table has.
static uint64_t foreign_debug_string_capacity(uint64_t wanted)
{
    uint64_t capacity = 64;
    while (capacity < wanted && capacity < BUSTER_FOREIGN_DEBUG_STRING_SLOTS)
    {
        capacity *= 2;
    }
    return capacity;
}

static bool foreign_debug_string_table_alloc(ForeignDebugStringPool* pool, uint64_t capacity)
{
    uint64_t* table = BUSTER_ARENA_PUSH_ARRAY(pool->arena, uint64_t, capacity);
    uint32_t* hashes = BUSTER_ARENA_PUSH_ARRAY(pool->arena, uint32_t, capacity);
    const bool result = table != 0 && hashes != 0;
    if (result)
    {
        pool->table = table;
        pool->hashes = hashes;
        pool->moved = 0;
        pool->mask = capacity - 1;
    }
    return result;
}

// A table of `capacity` slots (a power of two, at most BUSTER_FOREIGN_DEBUG_STRING_SLOTS, which a hash's low half
// tells apart) from the pool's arena, empty, in place of the pool's: the words the old one held, each at the first free
// slot from its hash's, and each old slot's new one in pool->moved, which is the old hashes' array. Returns false if the
// arena can't hold it.
static bool foreign_debug_string_table(ForeignDebugStringPool* pool, uint64_t capacity)
{
    uint64_t* table = BUSTER_ARENA_PUSH_ARRAY(pool->arena, uint64_t, capacity);
    uint32_t* hashes = BUSTER_ARENA_PUSH_ARRAY(pool->arena, uint32_t, capacity);
    const uint64_t old_capacity = pool->table != 0 ? pool->mask + 1 : 0;
    uint32_t* moved = pool->hashes;
    const bool result = table != 0 && hashes != 0;
    if (result)
    {
        memset(table, 0, capacity * sizeof(uint64_t));
        for (uint64_t old = 0; old < old_capacity; old += 1)
        {
            const uint64_t word = pool->table[old];
            if (word != 0)
            {
                const uint32_t hash = pool->hashes[old];
                uint64_t slot = hash & (capacity - 1);
                while (table[slot] != 0)
                {
                    slot = (slot + 1) & (capacity - 1);
                }
                table[slot] = word;
                hashes[slot] = hash;
                moved[old] = (uint32_t)slot;
            }
        }
        pool->table = table;
        pool->hashes = hashes;
        pool->moved = moved;
        pool->mask = capacity - 1;
    }
    return result;
}

// A failure of the pool: the arena's, or one that names section `index`.
static void foreign_debug_string_fail(ForeignDebugStringPool* pool, ForeignLinkError error, uint32_t index)
{
    if (pool->result.error == FOREIGN_LINK_ERROR_NONE)
    {
        pool->result.error = error;
        if (index != UINT32_MAX)
        {
            pool->result.object = pool->sections[index].object;
            pool->result.import = import_fail(error == FOREIGN_LINK_ERROR_CAPACITY ? IMPORT_ERROR_BOUNDS : IMPORT_ERROR_UNSUPPORTED, 0);
            pool->result.import.section = pool->sections[index].section;
        }
    }
}

// Whether every lane goes on: lane 0's answer, from the pool's result.
static bool foreign_debug_string_proceed(const ForeignDebugStringPool* pool)
{
    return lane_broadcast(lane_index() == 0 && pool->result.error == FOREIGN_LINK_ERROR_NONE ? 1 : 0, 0) != 0;
}

// Lane 0, once the lanes have met in pass 1: the first failure, the arena's before a section's and then by section;
// else a larger table if one was asked for (bit 1), of four times the slots and more until each lane can reserve the
// most that one wanted; and whether lanes have sections left (bit 0). Zero ends the pass: every lane is through, or
// the pool has failed.
static uint64_t foreign_debug_string_decide(ForeignDebugStringPool* pool, uint32_t lanes)
{
    uint32_t failed = UINT32_MAX;
    bool memory = false;
    for (uint32_t other = 0; other < lanes; other += 1)
    {
        const uint32_t section = pool->failed_section[other];
        const bool arena = pool->failed_memory[other] != 0;
        if (section != UINT32_MAX && (failed == UINT32_MAX || (arena && !memory) || (arena == memory && section < failed)))
        {
            failed = section;
            memory = arena;
        }
    }
    uint64_t result = 0;
    if (failed != UINT32_MAX)
    {
        foreign_debug_string_fail(pool, memory ? FOREIGN_LINK_ERROR_MEMORY : FOREIGN_LINK_ERROR_UNSUPPORTED, memory ? UINT32_MAX : failed);
    }
    else if (pool->grow != 0)
    {
        const uint64_t needed = 2 * (pool->inserted + (uint64_t)lanes * pool->wanted);
        uint64_t capacity = 4 * (pool->mask + 1);
        while (capacity < needed && capacity < BUSTER_FOREIGN_DEBUG_STRING_SLOTS)
        {
            capacity *= 2;
        }
        if (capacity < needed || capacity > BUSTER_FOREIGN_DEBUG_STRING_SLOTS || !foreign_debug_string_table(pool, capacity))
        {
            foreign_debug_string_fail(pool, FOREIGN_LINK_ERROR_MEMORY, UINT32_MAX);
        }
        pool->budget = capacity / 2 - pool->inserted;
        pool->grow = 0;
        pool->wanted = 0;
        result = pool->result.error == FOREIGN_LINK_ERROR_NONE ? 2 | 1 : 0;
    }
    else
    {
        result = pool->unfinished != 0 ? 1 : 0;
    }
    pool->unfinished = 0;
    return result;
}

// The slots of `count` strings at `found` (their low halves), each to where the larger table has it (pool->moved),
// eight at a time.
static void foreign_debug_string_move(const ForeignDebugStringPool* pool, uint64_t* found, uint64_t count)
{
    const __m512i low = _mm512_set1_epi64(UINT32_MAX);
    for (uint64_t i = 0; i < count; i += 8)
    {
        const __mmask8 held = (__mmask8)_bzhi_u32(0xff, count - i < 8 ? (uint32_t)(count - i) : 8);
        const __m512i old = _mm512_maskz_loadu_epi64(held, found + i);
        const __m256i moved = _mm512_mask_i64gather_epi32(_mm256_setzero_si256(), held, _mm512_and_si512(old, low), pool->moved, 4);
        _mm512_mask_storeu_epi64(found + i, held, _mm512_or_si512(_mm512_andnot_si512(low, old), _mm512_cvtepu32_epi64(moved)));
    }
}

// A pool's strings merged (see the file's comment), by every lane of the calling thread's group: the sections' maps,
// and the block (pool->merged, pool->merged_bytes) from the pool's arena. Lane 0 reads pool->result after it.
static void foreign_debug_strings_merge(ForeignDebugStringPool* pool)
{
    const uint32_t lane = lane_index();
    const uint32_t lanes = lane_count();
    const Range64 range = lane_range_by_cost(pool->costs, pool->count);
    // A lane's strings in one of its scratch arenas, a section's one array, and its candidates in another.
    Scratch scratch = scratch_begin(pool->arena);
    Scratch candidates = scratch_begin(scratch.arena);
    if (lane == 0)
    {
        // The first table, by an estimate of the distinct strings: the largest section's, which a compiler emits once
        // each, at the rate of the NULs in its first 32 KB; and a 32nd of the other sections' at that rate (of #4273's
        // C++ objects' strings a 27th aren't in an object before, 140,000 of 3.16 million; of its C objects' a 4th,
        // which take a larger table once). Two and a half slots a string keep the estimate's table under half full,
        // but no more than every byte could need; a larger one follows where that is too few.
        const uint64_t bytes = pool->costs[pool->count - 1];
        const uint64_t every = foreign_debug_string_capacity(2 * bytes + 2);
        uint64_t largest = 0;
        uint32_t sample = 0;
        for (uint32_t s = 0; s < pool->count; s += 1)
        {
            const uint64_t size = pool->costs[s] - (s != 0 ? pool->costs[s - 1] : 0);
            sample = size > largest ? s : sample;
            largest = size > largest ? size : largest;
        }
        const uint64_t sampled = largest < 32768 ? largest : 32768;
        uint64_t nuls = 0;
        for (uint64_t at = 0; at < sampled; at += 64)
        {
            const __mmask64 loaded = sampled - at >= 64 ? ~0ull : _bzhi_u64(~0ull, (uint32_t)(sampled - at));
            const __m512i block = _mm512_maskz_loadu_epi8(loaded, pool->sections[sample].bytes + at);
            nuls += (uint64_t)__builtin_popcountll(_mm512_mask_testn_epi8_mask(loaded, block, block));
        }
        const uint64_t strings = (nuls + 1) * (largest + (bytes - largest) / 32) / (sampled != 0 ? sampled : 1);
        const uint64_t first = foreign_debug_string_capacity(pool->first_capacity != 0 ? pool->first_capacity : strings * 5 / 2);
        const uint64_t capacity = pool->first_capacity == 0 && every < first ? every : first;
        pool->failed_section = BUSTER_ARENA_PUSH_ARRAY(pool->arena, uint32_t, lanes);
        pool->failed_memory = BUSTER_ARENA_PUSH_ARRAY(pool->arena, uint8_t, lanes);
        // The two scratch arenas are the thread's, and neither is the pool's, which the tables come from.
        const bool apart = scratch.arena != candidates.arena && candidates.arena != pool->arena;
        const bool held = pool->failed_section != 0 && pool->failed_memory != 0 && apart && foreign_debug_string_table_alloc(pool, capacity);
        for (uint32_t other = 0; held && other < lanes; other += 1)
        {
            pool->failed_section[other] = UINT32_MAX;
            pool->failed_memory[other] = 0;
        }
        pool->budget = capacity / 2;
        foreign_debug_string_fail(pool, held ? FOREIGN_LINK_ERROR_NONE : FOREIGN_LINK_ERROR_MEMORY, UINT32_MAX);
    }
    // Pass 1, in rounds: a round ends when every lane is through its sections or has stopped for a larger table.
    bool more = foreign_debug_string_proceed(pool);
    if (more)
    {
        const Range64 zero_range = lane_range(pool->mask + 1);
        if (zero_range.begin < zero_range.end)
        {
            memset(pool->table + zero_range.begin, 0, (zero_range.end - zero_range.begin) * sizeof(uint64_t));
        }
        lane_sync();
    }
    const uint64_t begin = range.begin;
    const uint64_t end = range.end;
    const uint64_t step = 1;
    ForeignDebugStringLane mine = { .section = begin, .strings = scratch.arena, .arena = candidates.arena };
    while (more)
    {
        if (!foreign_debug_string_work(pool, &mine, end, step, lanes))
        {
            __atomic_fetch_add(&pool->unfinished, 1, __ATOMIC_RELAXED);
        }
        lane_sync();
        const uint64_t decision = lane_broadcast(lane == 0 ? foreign_debug_string_decide(pool, lanes) : 0, 0);
        if ((decision & 2) != 0)
        {
            // The slots the lane has recorded, to the larger table's: its sections before the one it is in, and that
            // one's strings so far.
            for (uint64_t s = begin; s < end && s <= mine.section; s += step)
            {
                const ForeignDebugStringSection* section = &pool->sections[s];
                foreign_debug_string_move(pool, section->found, s < mine.section ? section->count : mine.done);
            }
            lane_sync();
        }
        more = (decision & 1) != 0;
    }
    // Pass 2: the candidates that kept their slots, each section's in the order of its strings; their bytes.
    const bool inserted = foreign_debug_string_proceed(pool);
    if (inserted)
    {
        uint64_t kept = 0;
        for (uint64_t c = 0; c < mine.candidate_count; c += 1)
        {
            const ForeignDebugStringCandidate candidate = mine.candidates[c];
            ForeignDebugStringSection* section = &pool->sections[candidate.section];
            const uint64_t word = __atomic_load_n(&pool->table[section->found[candidate.ordinal] & UINT32_MAX], __ATOMIC_RELAXED);
            if ((word & BUSTER_FOREIGN_DEBUG_STRING_OCCURRENCE_MASK) == ((uint64_t)candidate.section << 32 | candidate.start))
            {
                mine.candidates[kept] = candidate;
                kept += 1;
                section->kept_bytes += (uint64_t)candidate.length + 1;
            }
        }
        mine.candidate_count = kept;
    }
    lane_sync();
    if (lane == 0 && inserted)
    {
        uint64_t bytes = 0;
        uint64_t strings = 0;
        for (uint32_t s = 0; s < pool->count; s += 1)
        {
            pool->sections[s].kept_base = bytes;
            bytes += pool->sections[s].kept_bytes;
            strings += pool->sections[s].count;
        }
        // The block, and the maps' strings (the sections' in one push).
        const bool fits = bytes <= pool->limit;
        pool->merged_bytes = bytes;
        pool->merged = fits ? arena_push(pool->arena, bytes, 1) : 0;
        uint64_t* placed = fits ? BUSTER_ARENA_PUSH_ARRAY(pool->arena, uint64_t, strings) : 0;
        pool->slot_places = pool->hashes;
        const bool held = pool->merged != 0 && placed != 0;
        for (uint32_t s = 0; held && s < pool->count; s += 1)
        {
            pool->sections[s].strings = placed;
            placed += pool->sections[s].count;
        }
        if (!fits)
        {
            foreign_debug_string_fail(pool, FOREIGN_LINK_ERROR_CAPACITY, 0);
        }
        else if (!held)
        {
            foreign_debug_string_fail(pool, FOREIGN_LINK_ERROR_MEMORY, UINT32_MAX);
        }
    }
    if (foreign_debug_string_proceed(pool) && inserted)
    {
        uint32_t current = UINT32_MAX;
        uint64_t at = 0;
        for (uint64_t c = 0; c < mine.candidate_count; c += 1)
        {
            const ForeignDebugStringCandidate candidate = mine.candidates[c];
            const ForeignDebugStringSection* section = &pool->sections[candidate.section];
            at = candidate.section != current ? section->kept_base : at;
            current = candidate.section;
            memcpy(pool->merged + at, section->bytes + candidate.start, (uint64_t)candidate.length + 1);
            pool->slot_places[section->found[candidate.ordinal] & UINT32_MAX] = (uint32_t)(pool->base + at);
            at += (uint64_t)candidate.length + 1;
        }
        lane_sync();
        // Pass 3: each string's start and its place, its slot's, with prefetch ahead instead of vpgather.
        const uint32_t* slot_places = pool->slot_places;
        for (uint64_t s = begin; s < end; s += step)
        {
            const ForeignDebugStringSection* section = &pool->sections[s];
            const uint64_t* found = section->found;
            uint64_t* strings = section->strings;
            const uint32_t count = section->count;
            uint32_t i = 0;
            for (; i + 8 <= count; i += 8)
            {
                if (i + 40 <= count)
                {
                    for (uint32_t k = 0; k < 8; k += 1)
                    {
                        _mm_prefetch((const char*)&slot_places[found[i + 32 + k] & UINT32_MAX], _MM_HINT_T0);
                    }
                }
                for (uint32_t k = 0; k < 8; k += 1)
                {
                    const uint64_t entry = found[i + k];
                    strings[i + k] = (entry & ~UINT64_C(0xffffffff)) | slot_places[entry & UINT32_MAX];
                }
            }
            for (; i < count; i += 1)
            {
                const uint64_t entry = found[i];
                strings[i] = (entry & ~UINT64_C(0xffffffff)) | slot_places[entry & UINT32_MAX];
            }
        }
    }
    lane_sync();
    scratch_end(candidates);
    scratch_end(scratch);
}
