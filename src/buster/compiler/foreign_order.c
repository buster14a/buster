// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Canonical foreign-name publication (#734). Include from foreign.c after its winner fold. Resolution retains its
// partition-local hash IDs; only this immutable output permutation gives them positions. The global symbol ordinal
// already packs (round, item): foreign_parse checks each round's cumulative end below UINT32_MAX before publishing
// it. Library-only names form a second range, never a bit stolen from that full-width ordinal.

// Sixteen low/high-half digits, including masked tails. Neither load forms a pointer beyond the readable range.
static __m512i foreign_order_digits(const uint64_t* keys, uint32_t count, uint32_t shift)
{
    const uint32_t first = count < 8 ? count : 8;
    const uint32_t second = count > 8 ? count - 8 : 0;
    const __m512i low = _mm512_maskz_loadu_epi64((__mmask8)_bzhi_u32(0xff, first), keys);
    const __m512i high = _mm512_maskz_loadu_epi64((__mmask8)_bzhi_u32(0xff, second), keys + first);
    const __m512i amount = _mm512_set1_epi64(shift);
    const __m256i a = _mm512_cvtepi64_epi32(_mm512_srlv_epi64(low, amount));
    const __m256i b = _mm512_cvtepi64_epi32(_mm512_srlv_epi64(high, amount));
    return _mm512_inserti64x4(_mm512_castsi256_si512(a), b, 1);
}

// Values at opaque u32 name IDs: a signed i32 gather cannot address IDs with bit 31 set from the original base.
// Split the mask at that bit and use nonnegative offsets from each half's base. Form the upper base only when a
// live ID proves that half belongs to the map; ordinary small maps never form an out-of-range pointer.
// The standalone resolver benchmark includes this module without the conversion consumer.
static __attribute__((unused)) __m512i foreign_order_values(const uint64_t* keys, uint32_t count, const uint32_t* values)
{
    __m512i result;
    const __mmask16 mask = (__mmask16)_bzhi_u32(0xffff, count);
    const __m512i ids = foreign_order_digits(keys, count, 0);
    const __m512i half = _mm512_set1_epi32(INT32_MAX);
    const __mmask16 upper = mask & _mm512_cmp_epu32_mask(ids, half, _MM_CMPINT_GT);
    const __m512i offsets = _mm512_and_si512(ids, half);
    result = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), mask ^ upper, offsets, values, 4);
    if (upper != 0)
    {
        result = _mm512_mask_i32gather_epi32(result, upper, offsets, values + (1ull << 31), 4);
    }
    return result;
}

static void foreign_order_histogram_vector(const uint64_t* keys, uint32_t count, uint32_t shift, uint32_t out_histogram[256])
{
    uint32_t counts[4][256] = { 0 };
    const __m512i byte_mask = _mm512_set1_epi32(255);
    for (uint32_t begin = 0; begin < count; begin += 16)
    {
        const uint32_t lanes = count - begin < 16 ? count - begin : 16;
        const __m512i digits = _mm512_and_si512(foreign_order_digits(keys + begin, lanes, shift), byte_mask);
        uint32_t buckets[16];
        _mm512_storeu_si512(buckets, digits);
        uint32_t lane = 0;
        for (; lane + 4 <= lanes; lane += 4)
        {
            counts[0][buckets[lane + 0]] += 1;
            counts[1][buckets[lane + 1]] += 1;
            counts[2][buckets[lane + 2]] += 1;
            counts[3][buckets[lane + 3]] += 1;
        }
        for (; lane < lanes; lane += 1)
        {
            counts[0][buckets[lane]] += 1;
        }
    }
    for (uint32_t bucket = 0; bucket < 256; bucket += 1)
    {
        out_histogram[bucket] = counts[0][bucket] + counts[1][bucket] + counts[2][bucket] + counts[3][bucket];
    }
}

static void foreign_order_scatter_vector(const uint64_t* input, uint64_t* output, uint32_t count, uint32_t shift, uint32_t histogram[256])
{
    const __m512i byte_mask = _mm512_set1_epi32(255);
    for (uint32_t begin = 0; begin < count; begin += 16)
    {
        const uint32_t lanes = count - begin < 16 ? count - begin : 16;
        const __m512i digits = _mm512_and_si512(foreign_order_digits(input + begin, lanes, shift), byte_mask);
        uint32_t buckets[16];
        _mm512_storeu_si512(buckets, digits);
        for (uint32_t lane = 0; lane < lanes; lane += 1)
        {
            const uint32_t bucket = buckets[lane];
            output[histogram[bucket]] = input[begin + lane];
            histogram[bucket] += 1;
        }
    }
}

// The high half is the complete checked first-record ordinal, the low half the opaque name ID. Stable byte radix
// count/place/fill. The exact path takes all four digits; vector skips only digits proved constant while keys were
// packed. IDs never break an ordinal tie: distinct names cannot have the same first record. Return the buffer holding
// the last completed pass.
static uint64_t* foreign_order_sort(uint64_t* keys, uint64_t* temporary, uint32_t count, ForeignPath path, uint32_t varying)
{
    uint64_t* input = keys;
    uint64_t* output = temporary;
    for (uint32_t pass = 0; count > 1 && pass < 4; pass += 1)
    {
        if (path == FOREIGN_PATH_EXACT || ((varying >> (pass * 8)) & 255) != 0)
        {
            uint32_t histogram[256] = { 0 };
            const uint32_t shift = 32 + pass * 8;
            if (path == FOREIGN_PATH_VECTOR)
            {
                foreign_order_histogram_vector(input, count, shift, histogram);
                uint32_t total = 0;
                for (uint32_t bucket = 0; bucket < 256; bucket += 1)
                {
                    const uint32_t frequency = histogram[bucket];
                    histogram[bucket] = total;
                    total += frequency;
                }
                foreign_order_scatter_vector(input, output, count, shift, histogram);
            }
            else
            {
                for (uint32_t i = 0; i < count; i += 1)
                {
                    histogram[(uint32_t)(input[i] >> shift) & 255] += 1;
                }
                uint32_t total = 0;
                for (uint32_t bucket = 0; bucket < 256; bucket += 1)
                {
                    const uint32_t frequency = histogram[bucket];
                    histogram[bucket] = total;
                    total += frequency;
                }
                for (uint32_t i = 0; i < count; i += 1)
                {
                    const uint32_t bucket = (uint32_t)(input[i] >> shift) & 255;
                    output[histogram[bucket]++] = input[i];
                }
            }
            uint64_t* swap = input;
            input = output;
            output = swap;
        }
    }
    return input;
}

// Lane 0 after all winners join. Replace first-record keys by the ordered (ordinal, ID) pairs in the same persistent
// column. Temporary keys die before the next consumer, while the permutation lives with Foreign. No hash table,
// record, symbol-name map or lookup ID changes. Allocation failure rejects resolution before conversion is allowed.
static bool foreign_name_order(ForeignNames* names, Arena* arena, ForeignPath path)
{
    Scratch scratch = scratch_begin(arena);
    uint64_t* keys = BUSTER_ARENA_PUSH_ARRAY(scratch.arena, uint64_t, (uint64_t)names->count + 1);
    bool result = keys != 0;
    uint32_t regular = 0;
    for (uint32_t id = 0; result && id < names->count; id += 1)
    {
        const uint64_t first = names->order[id];
        result = first != 0 && first < (2ull << 32) && (uint32_t)first != 0;
        regular += first >> 32 == 0 ? 1 : 0;
    }
    uint32_t cursor[2] = { 0, regular };
    uint32_t any[2] = { 0, 0 };
    uint32_t every[2] = { UINT32_MAX, UINT32_MAX };
    for (uint32_t id = 0; result && id < names->count; id += 1)
    {
        const uint64_t first = names->order[id];
        const uint32_t class = (uint32_t)(first >> 32);
        const uint32_t ordinal = (uint32_t)first - 1;
        keys[cursor[class]++] = ((uint64_t)ordinal << 32) | id;
        any[class] |= ordinal;
        every[class] &= ordinal;
    }
    // All raw keys are consumed. Each class can now alternate between its scratch and permanent ranges.
    for (uint32_t class = 0; result && class < 2; class += 1)
    {
        const uint32_t begin = class == 0 ? 0 : regular;
        const uint32_t count = class == 0 ? regular : names->count - regular;
        if (count != 0)
        {
            uint64_t* order = names->order + begin;
            const uint64_t* sorted = foreign_order_sort(keys + begin, order, count, path, any[class] ^ every[class]);
            if (sorted != order)
            {
                memcpy(order, sorted, (uint64_t)count * sizeof(*order));
            }
        }
    }
    scratch_end(scratch);
    return result;
}
