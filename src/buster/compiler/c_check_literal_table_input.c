// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #658's bounded file-scope integer and float/double tables, and block-scope statics', rows and records' (#1383). Prove the complete literal/comma grammar and every warning-free
// conversion before changing reader state. One retained bytes part replaces the elements' graph and plans.
// Unsupported syntax, formats, widths, excess elements and conversions keep the ordinary source path exactly.
// The SIMD grammar reads bounded 64-token blocks; small literals decode 16 spellings and stores narrow 8 values.
// Source records and payloads belong to the input arena. Failed candidates roll back its suffix and scratch.

#include "c_check_constant_bytes.c"

#define BUSTER_CHECK_LITERAL_TABLE_MINIMUM 128u
#define BUSTER_CHECK_LITERAL_TABLE_BATCH 16u

// Empty lists and a final unary minus are ineligible; one trailing comma is allowed. Every predecessor is carried
// across blocks, including a minus at lane 63. Only the outer braces have been removed from [begin,end).
static uint32_t check_literal_table_shape(const uint8_t* kinds, uint32_t begin, uint32_t end)
{
    uint32_t count = 0;
    uint32_t previous = PARSE_KIND_COMMA;
    bool valid = begin < end;
    for (uint32_t first = begin; valid && first < end;)
    {
        const uint32_t left = end - first;
        const uint32_t take = left < 64 ? left : 64;
        const uint64_t lanes = take == 64 ? UINT64_MAX : (UINT64_C(1) << take) - 1;
        const __m512i block = _mm512_maskz_loadu_epi8((__mmask64)lanes, kinds + first);
        const uint64_t numbers = lanes & _mm512_cmpeq_epi8_mask(block, _mm512_set1_epi8(PARSE_KIND_NUMBER));
        const uint64_t commas = lanes & _mm512_cmpeq_epi8_mask(block, _mm512_set1_epi8(PARSE_KIND_COMMA));
        const uint64_t minus = lanes & _mm512_cmpeq_epi8_mask(block, _mm512_set1_epi8(PARSE_KIND_MINUS));
        const uint64_t number_before = numbers << 1 | (previous == PARSE_KIND_NUMBER);
        const uint64_t comma_before = commas << 1 | (previous == PARSE_KIND_COMMA);
        const uint64_t minus_before = minus << 1 | (previous == PARSE_KIND_MINUS);
        valid = (numbers | commas | minus) == lanes && (numbers & ~(comma_before | minus_before)) == 0 &&
                (minus & ~comma_before) == 0 && (commas & ~number_before) == 0;
        count += (uint32_t)__builtin_popcountll(numbers);
        previous = kinds[first + take - 1];
        first += take;
    }
    return valid && previous != PARSE_KIND_MINUS ? count : 0;
}

// The lanes of `bits` that follow an odd count of its set bits, with `carry` a set bit before lane 0: a prefix XOR.
static uint64_t check_literal_table_parity(uint64_t bits, bool carry)
{
    uint64_t parity = bits;
    parity ^= parity << 1;
    parity ^= parity << 2;
    parity ^= parity << 4;
    parity ^= parity << 8;
    parity ^= parity << 16;
    parity ^= parity << 32;
    return carry ? ~parity : parity;
}

// A table of rows (#1383): one or more `{ list }` of check_literal_table_shape's grammar, separated by commas with one
// trailing comma allowed, and nothing deeper; returns the numbers' count, or 0, and the rows' count in `rows_found`. With
// `exact` every row holds exactly `columns` numbers (a record's members); without, from 1 to `columns`, the rest of a short
// row being zeros. An empty, elided or excess row, a deeper brace and anything else is ineligible. The SIMD form reads 64
// token kinds a block: each kind's predecessor (carried from the block before) and brace depth, the lanes after an odd
// count of braces (check_literal_table_parity, its carry the depth). A `{` must be at depth 0 and a `}` at 1, so depth
// stays 0 or 1 and its parity is it. Each `}`'s numbers before it, from the table's start, are a popcount; as numbers
// are only inside rows, that less the `}` before it's (kept across blocks) is its row's count.
static uint32_t check_literal_table_rows(const uint8_t* kinds, uint32_t begin, uint32_t end, uint64_t columns, bool exact, uint64_t* rows_found)
{
    uint64_t count = 0;
    uint64_t rows = 0;
    uint64_t row_begin = 0;
    uint32_t previous = PARSE_KIND_COMMA;
    bool inside = false;
    bool valid = begin < end && columns != 0;
    for (uint32_t first = begin; valid && first < end;)
    {
        const uint32_t left = end - first;
        const uint32_t take = left < 64 ? left : 64;
        const uint64_t lanes = take == 64 ? UINT64_MAX : (UINT64_C(1) << take) - 1;
        const __m512i block = _mm512_maskz_loadu_epi8((__mmask64)lanes, kinds + first);
        const uint64_t numbers = lanes & _mm512_cmpeq_epi8_mask(block, _mm512_set1_epi8(PARSE_KIND_NUMBER));
        const uint64_t commas = lanes & _mm512_cmpeq_epi8_mask(block, _mm512_set1_epi8(PARSE_KIND_COMMA));
        const uint64_t minus = lanes & _mm512_cmpeq_epi8_mask(block, _mm512_set1_epi8(PARSE_KIND_MINUS));
        const uint64_t opens = lanes & _mm512_cmpeq_epi8_mask(block, _mm512_set1_epi8(PARSE_KIND_L_BRACE));
        const uint64_t closes = lanes & _mm512_cmpeq_epi8_mask(block, _mm512_set1_epi8(PARSE_KIND_R_BRACE));
        const uint64_t after = check_literal_table_parity(opens | closes, inside);
        const uint64_t before = after << 1 | inside;
        const uint64_t number_before = numbers << 1 | (previous == PARSE_KIND_NUMBER);
        const uint64_t comma_before = commas << 1 | (previous == PARSE_KIND_COMMA);
        const uint64_t minus_before = minus << 1 | (previous == PARSE_KIND_MINUS);
        const uint64_t open_before = opens << 1 | (previous == PARSE_KIND_L_BRACE);
        const uint64_t close_before = closes << 1 | (previous == PARSE_KIND_R_BRACE);
        valid = (numbers | commas | minus | opens | closes) == lanes && ((numbers | minus) & ~after) == 0 && (opens & before) == 0 &&
                (closes & ~before) == 0 && (numbers & ~(comma_before | minus_before | open_before)) == 0 &&
                (minus & ~(comma_before | open_before)) == 0 && (commas & ~(number_before | close_before)) == 0 &&
                (opens & ~comma_before) == 0 && (closes & ~(number_before | comma_before)) == 0;
        // Numbers are only inside rows, so a row's are those since the `}` before it.
        for (uint64_t pending = closes; valid && pending != 0; pending &= pending - 1)
        {
            const uint64_t at = count + (uint64_t)__builtin_popcountll(numbers & ((pending & (0 - pending)) - 1));
            rows += 1;
            valid = at - row_begin != 0 && (exact ? at - row_begin == columns : at - row_begin <= columns);
            row_begin = at;
        }
        count += (uint64_t)__builtin_popcountll(numbers);
        inside = (after >> (take - 1) & 1) != 0;
        previous = kinds[first + take - 1];
        first += take;
    }
    valid = valid && !inside && (previous == PARSE_KIND_R_BRACE || previous == PARSE_KIND_COMMA) && count <= UINT32_MAX;
    *rows_found = valid ? rows : 0;
    return valid ? (uint32_t)count : 0;
}

// Where a literal table's elements are read from: the source range of the last one read, kept from element to element
// (a table's numbers written in one file are in one range, which pp_find_range then searches for once rather than for
// each element); and the span of the location space from the table's first number to its last, where those are in one
// range and its bytes hold no splice (check_literal_table_span), whose numbers' bytes are their spellings without a scan
// of each. `clean_end` is 0 for no such span.
typedef struct CheckLiteralTableSource CheckLiteralTableSource;
struct CheckLiteralTableSource
{
    const uint8_t* bytes;
    uint32_t base;
    uint32_t length;
    const uint8_t* clean;
    uint32_t clean_begin;
    uint32_t clean_end;
};

// Common bin2c spellings: one to three decimal digits (without an octal prefix), or exactly two hexadecimal digits.
// Each word contains only bytes copied within its spelling, with zero padding. Other integer forms use the full-width
// register decoder. Floating, malformed and imaginary forms leave their diagnostics to the full checker.
static __mmask16 check_literal_table_small(const uint32_t* words, const uint32_t* lengths, uint32_t* decoded, __mmask16 lanes)
{
    const __m512i text = _mm512_loadu_si512(words);
    const __m512i length = _mm512_loadu_si512(lengths);
    const __m512i byte = _mm512_set1_epi32(255);
    const __m512i a = _mm512_and_si512(text, byte);
    const __m512i b = _mm512_and_si512(_mm512_srli_epi32(text, 8), byte);
    const __m512i c = _mm512_and_si512(_mm512_srli_epi32(text, 16), byte);
    const __m512i d = _mm512_srli_epi32(text, 24);
    const __m512i zero = _mm512_set1_epi32('0');
    const __m512i nine = _mm512_set1_epi32(9);
    const __m512i da = _mm512_sub_epi32(a, zero);
    const __m512i db = _mm512_sub_epi32(b, zero);
    const __m512i dc = _mm512_sub_epi32(c, zero);
    const __mmask16 one = _mm512_cmpeq_epi32_mask(length, _mm512_set1_epi32(1));
    const __mmask16 two = _mm512_cmpeq_epi32_mask(length, _mm512_set1_epi32(2));
    const __mmask16 three = _mm512_cmpeq_epi32_mask(length, _mm512_set1_epi32(3));
    const __mmask16 decimal = (one | two | three) & _mm512_cmple_epu32_mask(da, nine) &
                             (one | (_mm512_cmpneq_epi32_mask(da, _mm512_setzero_si512()) & _mm512_cmple_epu32_mask(db, nine))) &
                             (~three | _mm512_cmple_epu32_mask(dc, nine));
    __m512i value = _mm512_mask_add_epi32(da, two | three, _mm512_mullo_epi32(da, _mm512_set1_epi32(10)), db);
    value = _mm512_mask_add_epi32(value, three, _mm512_mullo_epi32(value, _mm512_set1_epi32(10)), dc);
    const __m512i hc = _mm512_or_si512(c, _mm512_set1_epi32(32));
    const __m512i hd = _mm512_or_si512(d, _mm512_set1_epi32(32));
    const __m512i cc = _mm512_sub_epi32(hc, _mm512_set1_epi32('a'));
    const __m512i cd = _mm512_sub_epi32(hd, _mm512_set1_epi32('a'));
    const __m512i dd = _mm512_sub_epi32(d, zero);
    const __mmask16 c_letter = _mm512_cmple_epu32_mask(cc, _mm512_set1_epi32(5));
    const __mmask16 d_letter = _mm512_cmple_epu32_mask(cd, _mm512_set1_epi32(5));
    const __mmask16 hex = _mm512_cmpeq_epi32_mask(length, _mm512_set1_epi32(4)) &
                         _mm512_cmpeq_epi32_mask(_mm512_and_si512(_mm512_or_si512(text, _mm512_set1_epi32(0x2000)), _mm512_set1_epi32(0xffff)), _mm512_set1_epi32(0x7830)) &
                         (c_letter | _mm512_cmple_epu32_mask(dc, nine)) & (d_letter | _mm512_cmple_epu32_mask(dd, nine));
    const __m512i high = _mm512_mask_add_epi32(dc, c_letter, cc, _mm512_set1_epi32(10));
    const __m512i low = _mm512_mask_add_epi32(dd, d_letter, cd, _mm512_set1_epi32(10));
    value = _mm512_mask_or_epi32(value, hex, _mm512_slli_epi32(high, 4), low);
    _mm512_storeu_si512(decoded, value);
    return lanes & (decimal | hex);
}

// Read all digits of a table element in 64-byte packets. Discard leading zeroes
// before collecting significant digits, including when an entire packet is zero.
static bool check_literal_table_value(const uint8_t* spelling, uint32_t length, bool negative, uint32_t width, bool is_signed, uint64_t* bits)
{
    uint32_t end = length;
    bool unsign = end != 0 && (spelling[end - 1] | 32u) == 'u';
    end -= unsign;
    const bool longer = end != 0 && (spelling[end - 1] | 32u) == 'l';
    if (longer)
    {
        end -= 1;
        const uint8_t last = spelling[end];
        end -= end != 0 && spelling[end - 1] == last;
    }
    if (!unsign && end != 0 && (spelling[end - 1] | 32u) == 'u')
    {
        unsign = true;
        end -= 1;
    }
    uint32_t radix = 10;
    uint32_t position = 0;
    if (end >= 2 && spelling[0] == '0')
    {
        const uint32_t next = spelling[1] | 32u;
        radix = next == 'x' ? 16 : next == 'b' ? 2 : 8;
        position = next == 'x' || next == 'b' || next == 'o' ? 2 : 0;
    }
    __m512i significant = _mm512_setzero_si512();
    uint32_t count = 0;
    const uint32_t limit = radix == 16 ? 16 : radix == 10 ? 20 : radix == 8 ? 22 : 64;
    bool previous_digit = false;
    bool valid = position < end;
    while (valid && position < end)
    {
        const uint32_t take = end - position < 64 ? end - position : 64;
        const __mmask64 live = _bzhi_u64(UINT64_MAX, take);
        const __m512i chars = _mm512_maskz_loadu_epi8(live, spelling + position);
        const __m512i decimal = _mm512_sub_epi8(chars, _mm512_set1_epi8('0'));
        const __m512i letter = _mm512_sub_epi8(_mm512_or_si512(chars, _mm512_set1_epi8(32)), _mm512_set1_epi8('a'));
        const __mmask64 alpha = _mm512_cmple_epu8_mask(letter, _mm512_set1_epi8(5));
        const __m512i values = _mm512_mask_add_epi8(decimal, alpha, letter, _mm512_set1_epi8(10));
        const uint64_t digits = live & (alpha | _mm512_cmple_epu8_mask(decimal, _mm512_set1_epi8(9))) &
                                _mm512_cmplt_epu8_mask(values, _mm512_set1_epi8((char)radix));
        const uint64_t quotes = live & _mm512_cmpeq_epi8_mask(chars, _mm512_set1_epi8('\''));
        const uint64_t nonzero = digits & _mm512_cmpneq_epi8_mask(values, _mm512_setzero_si512());
        const uint64_t keep = count != 0 ? digits : digits & (0 - _blsi_u64(nonzero));
        const uint32_t used = (uint32_t)__builtin_popcountll(keep);
        valid = (digits | quotes) == live && (quotes & ~((digits << 1) | previous_digit)) == 0 && used <= limit - count;
        if (valid)
        {
            const __m512i compact = _mm512_maskz_compress_epi8(keep, values);
            if (count == 0)
            {
                significant = compact;
            }
            else
            {
                const uint64_t append = _bzhi_u64(UINT64_MAX, count + used) ^ _bzhi_u64(UINT64_MAX, count);
                significant = _mm512_mask_expand_epi8(significant, append, compact);
            }
            count += used;
        }
        previous_digit = (digits >> (take - 1) & 1) != 0;
        position += take;
    }
    valid = valid && previous_digit;
    if (valid)
    {
        // Right-align the digits and form groups of four. Each group is below
        // radix^4, including in base 16 where the largest group is 65,535.
        const __m512i digits = _mm512_maskz_expand_epi8(~_bzhi_u64(UINT64_MAX, 64 - count), significant);
        const __m512i pairs = _mm512_maddubs_epi16(digits, _mm512_set1_epi16((short)(256 + radix)));
        const uint32_t square = radix * radix;
        const __m512i groups = _mm512_madd_epi16(pairs, _mm512_set1_epi32((int)(65536 + square)));
        const uint32_t fourth = square * square;
        const uint64_t eighth = (uint64_t)fourth * fourth;
        const __m512i eights = _mm512_add_epi64(_mm512_mul_epu32(groups, _mm512_set1_epi32((int)fourth)), _mm512_srli_epi64(groups, 32));
        const __m128i tail = _mm512_extracti64x2_epi64(eights, 3);
        uint64_t value = (uint64_t)_mm_cvtsi128_si64(tail) * eighth + (uint64_t)_mm_extract_epi64(tail, 1);
        if (count > 16)
        {
            // Sixteen digits of any supported radix fit in a word. A larger
            // prefix is possible only below radix 16, where radix^16 also fits.
            uint64_t chunks[8];
            _mm512_storeu_si512(chunks, eights);
            uint64_t prefix = 0;
            for (uint32_t i = (64 - count) / 8; i < 6; i += 1)
            {
                prefix = prefix * eighth + chunks[i];
            }
            valid = !__builtin_mul_overflow(prefix, eighth * eighth, &prefix) && !__builtin_add_overflow(prefix, value, &value);
        }
        // Unsigned negation wraps in the literal's own type before conversion
        // to the table element. A signed negation may reach its destination minimum.
        const bool unsigned_word = !longer && value <= UINT32_MAX && (unsign || (radix != 10 && value > INT32_MAX));
        const bool source_unsigned = unsign || unsigned_word || value > INT64_MAX;
        const bool below_zero = negative && value != 0 && !source_unsigned;
        const uint64_t number = negative ? (0 - value) & (unsigned_word ? UINT32_MAX : UINT64_MAX) : value;
        const uint64_t high = _bzhi_u64(UINT64_MAX, width - is_signed);
        valid = valid && (below_zero ? is_signed && value <= high + 1 : number <= high);
        if (valid)
        {
            *bits = number;
        }
    }
    return valid;
}

static bool check_literal_table_batch(CheckInputReader* reader, const CheckLiteralTableSource* source, const uint32_t* tokens, uint32_t count, uint32_t width, bool is_signed, uint8_t* destination)
{
    uint32_t words[BUSTER_CHECK_LITERAL_TABLE_BATCH] = { 0 };
    uint32_t lengths[BUSTER_CHECK_LITERAL_TABLE_BATCH] = { 0 };
    const uint8_t* spellings[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    // Most literal spellings fit in the packet's own storage. A spelling transformed by
    // the preprocessor stays alive until every lane has been validated and stored.
    uint8_t buffers[BUSTER_CHECK_LITERAL_TABLE_BATCH][8];
    uint8_t preceding[BUSTER_CHECK_LITERAL_TABLE_BATCH] = { 0 };
    uint32_t decoded[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    uint64_t values[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    const uint64_t mark = reader->scratch->length;
    bool valid = true;
    for (uint32_t lane = 0; valid && lane < count; lane += 1)
    {
        preceding[lane] = reader->parser->tokens.kinds[tokens[lane] - 1];
        const uint32_t index = parse_source_index(&reader->parser->tokens, tokens[lane]);
        const PPTokens* output = &reader->pp->output;
        const uint32_t begin = output->locations[index];
        const uint32_t end = output->values[index];
        if (output->kinds[index] == C_TOKEN_NUMERIC_CONSTANT && end > begin && begin >= source->clean_begin && end <= source->clean_end)
        {
            spellings[lane] = source->clean + (begin - source->clean_begin);
            lengths[lane] = end - begin;
        }
        else
        {
            valid = check_input_spelling_buffer(reader, tokens[lane], &spellings[lane], &lengths[lane], buffers[lane], sizeof(buffers[lane]));
        }
        if (valid && lengths[lane] <= sizeof(uint32_t))
        {
            words[lane] = (uint32_t)_mm_cvtsi128_si32(_mm_maskz_loadu_epi8((__mmask16)((1u << lengths[lane]) - 1), spellings[lane]));
        }
    }
    if (valid)
    {
        const __mmask16 lanes = (__mmask16)((1u << count) - 1);
        const __mmask16 small = check_literal_table_small(words, lengths, decoded, lanes);
        const __mmask16 negative = _mm_cmpeq_epi8_mask(_mm_loadu_si128((const __m128i*)preceding), _mm_set1_epi8(PARSE_KIND_MINUS));
        const __m512i magnitudes = _mm512_loadu_si512(decoded);
        const __m512i numbers = _mm512_mask_sub_epi32(magnitudes, negative, _mm512_setzero_si512(), magnitudes);
        // These unsuffixed magnitudes fit in int. Only a byte destination or a negative value
        // going to an unsigned destination can be out of range.
        // Shifting the signed range by half converts both endpoints to an unsigned
        // comparison. Every small literal fits the 16-bit range or a wider one.
        const uint32_t range = width == 8 ? UINT8_MAX : UINT16_MAX;
        const __m512i shifted = _mm512_add_epi32(numbers, _mm512_set1_epi32(is_signed ? (int32_t)(range / 2 + 1) : 0));
        if (_mm512_mask_cmpgt_epu32_mask(small, shifted, _mm512_set1_epi32((int32_t)range)))
        {
            arena_pop_to(reader->scratch, mark);
            return false;
        }
#if !__has_feature(memory_sanitizer)
        if (small == lanes && width <= 32)
        {
            if (width == 8)
            {
                _mm512_mask_cvtepi32_storeu_epi8(destination, lanes, numbers);
            }
            else if (width == 16)
            {
                _mm512_mask_cvtepi32_storeu_epi16(destination, lanes, numbers);
            }
            else
            {
                _mm512_mask_storeu_epi32(destination, lanes, numbers);
            }
            arena_pop_to(reader->scratch, mark);
            return true;
        }
#endif
        _mm512_storeu_si512(values, _mm512_cvtepi32_epi64(_mm512_castsi512_si256(numbers)));
        _mm512_storeu_si512(values + 8, _mm512_cvtepi32_epi64(_mm512_extracti64x4_epi64(numbers, 1)));
        for (uint32_t pending = lanes & ~small; valid && pending != 0; pending &= pending - 1)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(pending);
            valid = check_literal_table_value(spellings[lane], lengths[lane], (negative & (1u << lane)) != 0, width, is_signed, values + lane);
        }
    }
#if __has_feature(memory_sanitizer)
    // Clang MSan does not publish initialized shadow for AVX-512 masked narrowing stores.
    // Keep vector literal decoding, but use ordinary stores for its final bytes under MSan.
    // This preserves uninitialized-value detection instead of unpoisoning the destination.
    const bool scalar_store = true;
#else
    const bool scalar_store = false;
#endif
#if __has_feature(memory_sanitizer)
#pragma clang loop vectorize(disable) interleave(disable)
#endif
    for (uint32_t lane = 0; valid && scalar_store && lane < count; lane += 1)
    {
        memcpy(destination + (uint64_t)lane * (width / 8), values + lane, width / 8);
    }
    for (uint32_t first = 0; valid && !scalar_store && first < count; first += 8)
    {
        const uint32_t left = count - first;
        const __mmask8 live = (__mmask8)((1u << (left < 8 ? left : 8)) - 1);
        const __m512i numbers = _mm512_maskz_loadu_epi64(live, values + first);
        uint8_t* bytes = destination + (uint64_t)first * (width / 8);
        if (width == 8)
        {
            _mm512_mask_cvtepi64_storeu_epi8(bytes, live, numbers);
        }
        else if (width == 16)
        {
            _mm512_mask_cvtepi64_storeu_epi16(bytes, live, numbers);
        }
        else if (width == 32)
        {
            _mm512_mask_cvtepi64_storeu_epi32(bytes, live, numbers);
        }
        else
        {
            _mm512_mask_storeu_epi64(bytes, live, numbers);
        }
    }
    arena_pop_to(reader->scratch, mark);
    return valid;
}

// Keep the ordinary literal parser's rounding and range classification. Same-format real literals need no
// expression action; other source types use the ordinary unary/initializer actions, whose result is the value the
// ordinary path stores. A floating source rounds silently there (clang warns only under -Wimplicit-float-conversion),
// so `float t[] = { 0.1, ... }` stays compact. An integer must convert exactly, since clang warns by default when
// one changes value: test it in the host's exact 64-bit-significand format, not after rounding it to double.
// Range warnings, imaginary/bit-precise constants and malformed spellings retain dense checking.
// The value in `element`'s format (float, double or long double), as the ordinary path's constant holds it.
static bool check_literal_table_floating_number(CheckInputReader* reader, const uint8_t* spelling, uint32_t length, bool negative, TypeId element,
                                                long double* result_number)
{
    CheckLiteral literal = { 0 };
    check_literal_number(spelling, length, reader->scratch, &literal);
    reader->output->resource |= literal.resource;
    bool valid = literal.valid && !literal.resource && !literal.imaginary && literal.bit_width == 0 && literal.range == CHECK_LITERAL_RANGE_NONE;
    long double number = 0;
    if (valid && literal.real && literal.type == type_unqualified(element))
    {
        number = negative ? -literal.floating : literal.floating;
    }
    else if (valid)
    {
        CheckValue value = check_literal_value(literal);
        if (negative)
        {
            const CheckAction action = {
                .op = CHECK_OP_NEGATIVE,
                .operands = { value },
            };
            CheckActionResult result = { 0 };
            check_action_scalar(reader->types, &action, &result);
            reader->output->resource |= result.diagnostic == CHECK_DIAG_RESOURCE;
            valid = result.diagnostic == CHECK_DIAG_NONE && result.warnings == 0 && result.value.fault == CHECK_FAULT_NONE;
            value = result.value;
        }
        long double original = 0;
        const bool integer = value.constant_kind == CHECK_CONSTANT_INTEGER;
        if (valid && integer)
        {
            uint32_t width = 0;
            bool is_signed = false;
            valid = check_action_integer_type(reader->types, value.type, &width, &is_signed) && width <= 64;
            if (valid)
            {
                const unsigned __int128 magnitude = value.integer & check_action_mask(width);
                const __int128 signed_number = is_signed && (magnitude >> (width - 1)) != 0 ?
                                               (__int128)magnitude - ((__int128)1 << width) : (__int128)magnitude;
                original = (long double)signed_number;
            }
        }
        else if (valid)
        {
            valid = value.constant_kind == CHECK_CONSTANT_FLOATING;
            original = value.floating;
        }
        if (valid)
        {
            const CheckAction action = {
                .op = CHECK_OP_INITIALIZE,
                .operands = { value },
                .type = element,
            };
            CheckActionResult result = { 0 };
            check_action_scalar(reader->types, &action, &result);
            reader->output->resource |= result.diagnostic == CHECK_DIAG_RESOURCE;
            valid = result.diagnostic == CHECK_DIAG_NONE && result.warnings == 0 && result.value.fault == CHECK_FAULT_NONE &&
                    result.value.constant_kind == CHECK_CONSTANT_FLOATING && (!integer || result.value.floating == original);
            number = result.value.floating;
        }
    }
    *result_number = number;
    return valid;
}

// check_literal_table_floating_number's float or double value's bits.
static bool check_literal_table_floating_value(CheckInputReader* reader, const uint8_t* spelling, uint32_t length, bool negative, TypeId element, uint64_t* bits)
{
    long double number = 0;
    const bool valid = check_literal_table_floating_number(reader, spelling, length, negative, element, &number);
    if (valid)
    {
        *bits = 0;
        if (type_unqualified(element) == BUSTER_TYPE_FLOAT)
        {
            const float converted = (float)number;
            memcpy(bits, &converted, sizeof(converted));
        }
        else
        {
            const double converted = (double)number;
            memcpy(bits, &converted, sizeof(converted));
        }
    }
    return valid;
}

// Whether a number's spelling is an integer literal's: no '.', and no exponent ('e' in decimal, 'p' in hexadecimal).
static bool check_literal_table_integer_spelling(const uint8_t* spelling, uint32_t length)
{
    const bool hexadecimal = length > 2 && spelling[0] == '0' && (spelling[1] | 0x20) == 'x';
    const uint8_t exponent = hexadecimal ? 'p' : 'e';
    bool integer = true;
    for (uint32_t i = 0; integer && i < length; i += 1)
    {
        integer = spelling[i] != '.' && (spelling[i] | 0x20) != exponent;
    }
    return integer;
}

// Whether an integer literal's spelling may hold a value that `width`'s format (32: float, 64: double) can't: more
// digits than every value of that many is exact in, 2^24 or 2^53 being the format's least integer past which one isn't.
// Decimal: 7 or 15 digits; hexadecimal: 6 or 13; octal: 8 or 17; binary: 24 or 53. Leading zeros count, and digit
// separators don't, so the count errs only toward testing: a spelling counted short is still tested by its batch
// (check_literal_table_floating_value), only later.
static bool check_literal_table_integer_may_round(const uint8_t* spelling, uint32_t length, uint32_t width)
{
    const bool hexadecimal = length > 2 && spelling[0] == '0' && (spelling[1] | 0x20) == 'x';
    const bool binary = length > 2 && spelling[0] == '0' && (spelling[1] | 0x20) == 'b';
    const bool octal = !hexadecimal && !binary && length > 1 && spelling[0] == '0';
    const uint32_t first = hexadecimal || binary ? 2 : octal ? 1 : 0;
    const uint32_t limit = hexadecimal ? (width == 32 ? 6 : 13) : binary ? (width == 32 ? 24 : 53) : octal ? (width == 32 ? 8 : 17) : (width == 32 ? 7 : 15);
    uint32_t digits = 0;
    bool more = true;
    for (uint32_t i = first; more && i < length; i += 1)
    {
        const uint8_t c = spelling[i];
        const bool digit = (c >= '0' && c <= '9') || (hexadecimal && (c | 0x20) >= 'a' && (c | 0x20) <= 'f');
        digits += digit;
        more = digit || c == '\'';
    }
    return digits > limit;
}

// What check_literal_table_classify finds in a number's bytes: a line splice (or, with trigraphs, a '?'), which leaves
// its spelling to check_input_spelling; or an integer whose digits allow a value the format can't hold
// (check_literal_table_integer_may_round).
#define BUSTER_CHECK_LITERAL_TABLE_SPLICED 1u
#define BUSTER_CHECK_LITERAL_TABLE_ROUND 2u

// The scalar twin of check_literal_table_classify, and its oracle: `splices` says whether to look for splices, and
// `trigraphs` whether a '?' counts as one, as pp_remove_splices reads them; `round` whether to look for an integer that
// may round in `width`'s format.
static uint32_t check_literal_table_classify_scalar(const uint8_t* bytes, uint32_t length, uint32_t width, bool splices, bool trigraphs, bool round)
{
    bool spliced = false;
    for (uint32_t i = 0; splices && i < length; i += 1)
    {
        spliced = spliced || bytes[i] == '\\' || (trigraphs && bytes[i] == '?');
    }
    const bool rounds = round && !spliced && check_literal_table_integer_spelling(bytes, length) && check_literal_table_integer_may_round(bytes, length, width);
    return spliced ? BUSTER_CHECK_LITERAL_TABLE_SPLICED : rounds ? BUSTER_CHECK_LITERAL_TABLE_ROUND : 0;
}

// A number's category (BUSTER_CHECK_LITERAL_TABLE_SPLICED, _ROUND or neither) from one masked load of its bytes: masks of its
// splices, its '.' and exponent (an integer has none), and its digits up to the first character past its prefix that is
// neither a digit nor a separator. The masked-off lanes past `length` are never read. A number longer than 64 bytes takes
// the scalar twin.
static uint32_t check_literal_table_classify(const uint8_t* bytes, uint32_t length, uint32_t width, bool splices, bool trigraphs, bool round)
{
    uint32_t result = 0;
    if (length > 64)
    {
        result = check_literal_table_classify_scalar(bytes, length, width, splices, trigraphs, round);
    }
    else
    {
        const uint64_t live = length == 64 ? UINT64_MAX : (UINT64_C(1) << length) - 1;
        const __m512i text = _mm512_maskz_loadu_epi8((__mmask64)live, bytes);
        const uint64_t backslash = splices ? _mm512_cmpeq_epi8_mask(text, _mm512_set1_epi8('\\')) : 0;
        const uint64_t question = splices && trigraphs ? _mm512_cmpeq_epi8_mask(text, _mm512_set1_epi8('?')) : 0;
        const uint64_t spliced = live & (backslash | question);
        result = spliced != 0 ? BUSTER_CHECK_LITERAL_TABLE_SPLICED : 0;
        const __m512i lower = _mm512_or_si512(text, _mm512_set1_epi8(0x20));
        const bool hexadecimal = length > 2 && bytes[0] == '0' && (bytes[1] | 0x20) == 'x';
        // A '.' or an exponent makes it a floating literal, which most long numbers of a table are: no digits to count.
        const uint64_t floating = round && spliced == 0 ? live & (_mm512_cmpeq_epi8_mask(text, _mm512_set1_epi8('.')) |
                                                                  _mm512_cmpeq_epi8_mask(lower, _mm512_set1_epi8(hexadecimal ? 'p' : 'e'))) : 0;
        if (round && spliced == 0 && floating == 0)
        {
            const bool binary = length > 2 && bytes[0] == '0' && (bytes[1] | 0x20) == 'b';
            const bool octal = !hexadecimal && !binary && length > 1 && bytes[0] == '0';
            const uint32_t first = hexadecimal || binary ? 2 : octal ? 1 : 0;
            const uint32_t limit = hexadecimal ? (width == 32 ? 6 : 13) : binary ? (width == 32 ? 24 : 53) : octal ? (width == 32 ? 8 : 17) : (width == 32 ? 7 : 15);
            const uint64_t decimal = _mm512_cmple_epu8_mask(_mm512_sub_epi8(text, _mm512_set1_epi8('0')), _mm512_set1_epi8(9));
            const uint64_t letter = hexadecimal ? _mm512_cmple_epu8_mask(_mm512_sub_epi8(lower, _mm512_set1_epi8('a')), _mm512_set1_epi8(5)) : 0;
            const uint64_t digit = live & (decimal | letter);
            const uint64_t separator = live & _mm512_cmpeq_epi8_mask(text, _mm512_set1_epi8('\''));
            const uint64_t from = live & (UINT64_MAX << first);
            const uint64_t stops = from & ~(digit | separator);
            const uint64_t before = stops != 0 ? (stops & (0 - stops)) - 1 : UINT64_MAX;
            const uint32_t digits = (uint32_t)__builtin_popcountll(digit & from & before);
            result = digits > limit ? BUSTER_CHECK_LITERAL_TABLE_ROUND : 0;
        }
    }
    return result;
}

// The source of the numbers of tokens [begin, end) (CheckLiteralTableSource), its clean span found by one scan of its
// bytes for the splices pp_remove_splices reads ('\\', and with trigraphs '?'), or none where it has one. A final clean
// scratch spelling needs no scan (pp_without_splices).
static CheckLiteralTableSource check_literal_table_span(CheckInputReader* reader, uint32_t begin, uint32_t end)
{
    Preprocessor* pp = reader->pp;
    const PPTokens* output = &pp->output;
    const uint8_t* kinds = reader->parser->tokens.kinds;
    CheckLiteralTableSource result = { 0 };
    uint32_t first = begin;
    uint32_t last = end;
    while (first < end && kinds[first] != PARSE_KIND_NUMBER)
    {
        first += 1;
    }
    while (last > first && kinds[last - 1] != PARSE_KIND_NUMBER)
    {
        last -= 1;
    }
    const uint32_t location = first < last ? output->locations[parse_source_index(&reader->parser->tokens, first)] : 0;
    const uint32_t stop = first < last ? output->values[parse_source_index(&reader->parser->tokens, last - 1)] : 0;
    const uint32_t range = first < last ? pp_find_range(pp, location) : BUSTER_PP_NONE;
    if (range != BUSTER_PP_NONE)
    {
        const PPRange* record = &pp->ranges[range];
        result.bytes = record->bytes;
        result.base = record->base;
        result.length = record->length;
        if (stop > location && stop - record->base <= record->length)
        {
            const uint8_t* bytes = record->bytes + (location - record->base);
            const uint32_t length = stop - location;
            const Arena* clean = &pp->scratch[1];
            const bool final = (uintptr_t)bytes >= (uintptr_t)clean->base && (uintptr_t)bytes - (uintptr_t)clean->base < clean->capacity;
            const bool trigraphs = (pp->refine_flags & C_TOKENIZER_TRIGRAPHS) != 0;
            const bool spliced = !final && (memchr(bytes, '\\', length) != NULL || (trigraphs && memchr(bytes, '?', length) != NULL));
            result.clean = spliced ? NULL : bytes;
            result.clean_begin = spliced ? 0 : location;
            result.clean_end = spliced ? 0 : stop;
        }
    }
    return result;
}

// Element `token`'s spelling, as check_input_spelling makes it, and with `classify`, its category: whether it is an
// integer that may round (check_literal_table_classify). Only a number of 8 bytes or more for float, 16 for double, may
// be one (an integer of fewer has at most 7 or 15 digits), and a shorter one is passed by its token's length alone when
// `spelling` is null. A number token whose bytes are in one source range without a splice is spelled by those bytes
// (pp_spelling's pp_without_splices), which takes no scratch and no search but the range's, kept in `source`; any other
// token, and a spliced one, takes check_input_spelling, whose scratch the caller pops.
static bool check_literal_table_element(CheckInputReader* reader, CheckLiteralTableSource* source, uint32_t token, uint32_t width, bool classify,
                                        const uint8_t** spelling, uint32_t* length, uint32_t* category)
{
    Preprocessor* pp = reader->pp;
    const PPTokens* output = &pp->output;
    const uint32_t index = parse_source_index(&reader->parser->tokens, token);
    const uint32_t location = output->locations[index];
    const uint32_t end = output->values[index];
    const bool number = output->kinds[index] == C_TOKEN_NUMERIC_CONSTANT && end > location;
    const uint32_t shortest = width == 32 ? 8 : 16;
    // The bytes as written are at least as long as the spelling, which drops a splice's.
    const bool short_number = number && end - location < shortest;
    const bool spanned = number && source->clean_end != 0 && location >= source->clean_begin && end <= source->clean_end;
    bool valid = true;
    *category = 0;
    if (spanned && !(classify && short_number && spelling == NULL))
    {
        // In the clean span: its bytes are its spelling.
        const uint8_t* bytes = source->clean + (location - source->clean_begin);
        if (classify && !short_number)
        {
            *category = check_literal_table_classify(bytes, end - location, width, false, false, true);
        }
        if (spelling != NULL)
        {
            *spelling = bytes;
            *length = end - location;
        }
    }
    else if (!(classify && short_number && spelling == NULL))
    {
        if (number && !(location - source->base < source->length && end - source->base <= source->length))
        {
            const uint32_t range = pp_find_range(pp, location);
            source->bytes = range != BUSTER_PP_NONE ? pp->ranges[range].bytes : NULL;
            source->base = range != BUSTER_PP_NONE ? pp->ranges[range].base : 0;
            source->length = range != BUSTER_PP_NONE ? pp->ranges[range].length : 0;
        }
        const bool ranged = number && source->bytes != NULL && location - source->base < source->length && end - source->base <= source->length;
        const uint8_t* bytes = ranged ? source->bytes + (location - source->base) : NULL;
        // A clean scratch spelling is final, splices and all (pp_without_splices).
        const Arena* clean = &pp->scratch[1];
        const uintptr_t address = (uintptr_t)bytes;
        const bool final = ranged && address >= (uintptr_t)clean->base && address - (uintptr_t)clean->base < clean->capacity;
        const bool trigraphs = (pp->refine_flags & C_TOKENIZER_TRIGRAPHS) != 0;
        uint32_t kind = BUSTER_CHECK_LITERAL_TABLE_SPLICED;
        if (ranged)
        {
            kind = check_literal_table_classify(bytes, end - location, width, !final, trigraphs, classify);
        }
        const uint8_t* spelled = bytes;
        uint32_t spelled_length = end - location;
        if (kind == BUSTER_CHECK_LITERAL_TABLE_SPLICED)
        {
            valid = check_input_spelling(reader, token, &spelled, &spelled_length);
            kind = !valid ? 0 : check_literal_table_classify(spelled, spelled_length, width, false, false, classify);
        }
        *category = kind;
        if (spelling != NULL)
        {
            *spelling = spelled;
            *length = spelled_length;
        }
    }
    return valid;
}

// Converts, into `payload`, the elements of tokens [begin, end) that may hold an integer the format can't
// (BUSTER_CHECK_LITERAL_TABLE_ROUND), and marks them in `converted`, before any other conversion: so the refusals an
// integer's precision loss makes come first. One late in a table would otherwise come after every element before it was
// converted in vain, which the ordinary path then converts again: 28% slower than main on a 200,000-element table refused
// at its last element on the 9700X (#1210). Converting every integer of four characters or more first still left that
// table of exact long integers 23% slower, and gathering every element's spelling (check_input_spelling, kept in scratch
// for the batches) 6% slower. Now an element shorter than its format's shortest such integer (8 bytes for float, 16 for
// double) is passed by its token's length alone, and a longer one is read in place (check_literal_table_element), with
// nothing kept: the batches read the bytes again. The other late refusals (a range warning, an imaginary, bit-precise or
// malformed constant) are code that warns or fails, and keep their cost.
static bool check_literal_table_floating_integers(CheckInputReader* reader, CheckLiteralTableSource* source, uint32_t begin, uint32_t end, TypeId element,
                                                  uint32_t width, uint8_t* payload, uint64_t* converted)
{
    const uint8_t* kinds = reader->parser->tokens.kinds;
    const PPTokens* output = &reader->pp->output;
    const uint32_t unit = width / 8;
    const uint32_t shortest = width == 32 ? 8 : 16;
    uint32_t index = 0;
    bool valid = true;
    for (uint32_t token = begin; valid && token < end; token += 1)
    {
        const uint32_t at = parse_source_index(&reader->parser->tokens, token);
        // A number shorter as written than the shortest integer that may round (check_literal_table_element) passes by
        // its length alone, without a call.
        const bool short_number = kinds[token] == PARSE_KIND_NUMBER && output->kinds[at] == C_TOKEN_NUMERIC_CONSTANT &&
                                  output->values[at] > output->locations[at] && output->values[at] - output->locations[at] < shortest;
        if (kinds[token] == PARSE_KIND_NUMBER && !short_number)
        {
            const uint64_t mark = reader->scratch->length;
            const uint32_t location = output->locations[at];
            const uint32_t stop = output->values[at];
            // In the clean span its bytes are its spelling (check_literal_table_element), classified without a call.
            const bool spanned = output->kinds[at] == C_TOKEN_NUMERIC_CONSTANT && stop > location && source->clean_end != 0 &&
                                 location >= source->clean_begin && stop <= source->clean_end;
            const uint8_t* bytes = spanned ? source->clean + (location - source->clean_begin) : NULL;
            uint32_t category = 0;
            if (spanned)
            {
                category = check_literal_table_classify(bytes, stop - location, width, false, false, true);
            }
            else
            {
                valid = check_literal_table_element(reader, source, token, width, true, NULL, NULL, &category);
            }
            if (valid && category == BUSTER_CHECK_LITERAL_TABLE_ROUND)
            {
                const uint8_t* spelling = NULL;
                uint32_t length = 0;
                uint64_t bits = 0;
                valid = check_literal_table_element(reader, source, token, width, false, &spelling, &length, &category) &&
                        check_literal_table_floating_value(reader, spelling, length, kinds[token - 1] == PARSE_KIND_MINUS, element, &bits);
                memcpy(payload + (uint64_t)index * unit, &bits, unit);
                converted[index / 64] |= (uint64_t)valid << (index % 64);
            }
            arena_pop_to(reader->scratch, mark);
        }
        index += kinds[token] == PARSE_KIND_NUMBER;
    }
    return valid;
}

// Converts a batch's `count` elements (at most BUSTER_CHECK_LITERAL_TABLE_BATCH), their tokens and spellings given, into
// `destination`, but those `converted` marks, which are there already.
static bool check_literal_table_floating_batch(CheckInputReader* reader, const uint32_t* tokens, const uint8_t* const* spellings, const uint32_t* spelled,
                                               uint32_t converted, uint32_t count, TypeId element, uint32_t width, uint8_t* destination)
{
    uint32_t words[BUSTER_CHECK_LITERAL_TABLE_BATCH] = { 0 };
    // The decoder reads 16 lengths whatever the batch's count: a copy, zero past it.
    uint32_t lengths[BUSTER_CHECK_LITERAL_TABLE_BATCH] = { 0 };
    uint32_t decoded[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    uint64_t values[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    memcpy(lengths, spelled, (uint64_t)count * sizeof(uint32_t));
    // The parser's columns stay immutable and disjoint from output.
    const uint8_t* kinds = reader->parser->tokens.kinds;
    const uint32_t unit = width / 8;
    bool valid = true;
    for (uint32_t lane = 0; lane < count; lane += 1)
    {
        if (lengths[lane] <= sizeof(uint32_t))
        {
            memcpy(words + lane, spellings[lane], lengths[lane]);
        }
    }
    const __mmask16 lanes = (__mmask16)((1u << count) - 1);
    const __mmask16 small = check_literal_table_small(words, lengths, decoded, lanes);
    for (uint32_t lane = 0; valid && lane < count; lane += 1)
    {
        const bool negative = kinds[tokens[lane] - 1] == PARSE_KIND_MINUS;
        values[lane] = 0;
        if ((converted & (1u << lane)) != 0)
        {
            memcpy(values + lane, destination + (uint64_t)lane * unit, unit);
        }
        else if ((small & (1u << lane)) != 0)
        {
            // These int literals are at most 999, exactly representable in both formats. Negate as an int:
            // -0 is positive floating zero, unlike the floating literal -0.0.
            const int32_t number = negative ? -(int32_t)decoded[lane] : (int32_t)decoded[lane];
            if (width == 32)
            {
                const float converted_value = (float)number;
                memcpy(values + lane, &converted_value, sizeof(converted_value));
            }
            else
            {
                const double converted_value = (double)number;
                memcpy(values + lane, &converted_value, sizeof(converted_value));
            }
        }
        else
        {
            const uint64_t mark = reader->scratch->length;
            valid = check_literal_table_floating_value(reader, spellings[lane], lengths[lane], negative, element, values + lane);
            arena_pop_to(reader->scratch, mark);
        }
    }
#if __has_feature(memory_sanitizer)
    // As check_literal_table_batch's: MSan publishes no initialized shadow for AVX-512 masked narrowing stores, so the
    // final bytes take ordinary stores under it.
    const bool scalar_store = true;
#else
    const bool scalar_store = false;
#endif
#if __has_feature(memory_sanitizer)
#pragma clang loop vectorize(disable) interleave(disable)
#endif
    for (uint32_t lane = 0; valid && scalar_store && lane < count; lane += 1)
    {
        memcpy(destination + (uint64_t)lane * unit, values + lane, unit);
    }
    for (uint32_t at = 0; valid && !scalar_store && at < count; at += 8)
    {
        const uint32_t left = count - at;
        const __mmask8 live = (__mmask8)((1u << (left < 8 ? left : 8)) - 1);
        const __m512i representations = _mm512_maskz_loadu_epi64(live, values + at);
        uint8_t* bytes = destination + (uint64_t)at * unit;
        if (width == 32)
        {
            _mm512_mask_cvtepi64_storeu_epi32(bytes, live, representations);
        }
        else
        {
            _mm512_mask_storeu_epi64(bytes, live, representations);
        }
    }
    return valid;
}

// A floating table's `count` elements, tokens [begin, end): the integers that may round converted first
// (check_literal_table_floating_integers), then every element a batch at a time into `payload`, each batch's spellings
// read in place again (check_literal_table_element) and its scratch popped after it. The scratch holds only the
// converted bitset, and is popped once the table is decided.
static bool check_literal_table_floating(CheckInputReader* reader, uint32_t begin, uint32_t end, uint32_t count, TypeId element, uint32_t width, uint8_t* payload)
{
    const uint64_t mark = reader->scratch->length;
    const uint32_t words = (count + 63) / 64;
    uint64_t* converted = BUSTER_ARENA_PUSH_ARRAY(reader->scratch, uint64_t, words);
    reader->output->resource |= converted == NULL;
    if (converted != NULL)
    {
        memset(converted, 0, (uint64_t)words * sizeof(uint64_t));
    }
    CheckLiteralTableSource source = check_literal_table_span(reader, begin, end);
    bool valid = converted != NULL && check_literal_table_floating_integers(reader, &source, begin, end, element, width, payload, converted);
    const uint8_t* kinds = reader->parser->tokens.kinds;
    const PPTokens* output = &reader->pp->output;
    uint32_t tokens[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    const uint8_t* spellings[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    uint32_t lengths[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    uint32_t batch = 0;
    uint32_t written = 0;
    const uint64_t batch_mark = reader->scratch->length;
    for (uint32_t token = begin; valid && token < end; token += 1)
    {
        if (kinds[token] == PARSE_KIND_NUMBER)
        {
            const uint32_t at = parse_source_index(&reader->parser->tokens, token);
            const uint32_t location = output->locations[at];
            const uint32_t stop = output->values[at];
            // In the clean span its bytes are its spelling (check_literal_table_element), without a call.
            const bool spanned = output->kinds[at] == C_TOKEN_NUMERIC_CONSTANT && stop > location && source.clean_end != 0 &&
                                 location >= source.clean_begin && stop <= source.clean_end;
            uint32_t category = 0;
            tokens[batch] = token;
            spellings[batch] = spanned ? source.clean + (location - source.clean_begin) : NULL;
            lengths[batch] = stop - location;
            valid = spanned || check_literal_table_element(reader, &source, token, width, false, &spellings[batch], &lengths[batch], &category);
            batch += 1;
            if (valid && (batch == BUSTER_CHECK_LITERAL_TABLE_BATCH || written + batch == count))
            {
                // A batch is 16 elements from a multiple of 16, within one word of the bitset.
                const uint32_t marks = (uint32_t)(converted[written / 64] >> (written % 64)) & 0xffffu;
                valid = check_literal_table_floating_batch(reader, tokens, spellings, lengths, marks, batch, element, width, payload + (uint64_t)written * (width / 8));
                written += batch;
                batch = 0;
                arena_pop_to(reader->scratch, batch_mark);
            }
        }
    }
    arena_pop_to(reader->scratch, mark);
    return valid;
}

// Whether a record member's type is a floating one the table holds: float, double or x87 long double.
static bool check_literal_table_member_floating(TypeId member)
{
    const TypeId base = type_unqualified(member);
    return base == BUSTER_TYPE_FLOAT || base == BUSTER_TYPE_DOUBLE || base == BUSTER_TYPE_LONG_DOUBLE;
}

// A table of records (#1383): a struct whose members are all non-bit-field integers (not _Bool) of 8, 16, 32 or 64 bits,
// or float, double or long double, itself and they not volatile, so that each element's brace holds one number a member,
// in member order. Its first member's index in the type table and its member count, or false.
static bool check_literal_table_record(TypeTable* types, TypeId record, uint32_t* first, uint32_t* count)
{
    const TypeId bare = type_is_valid(types, record) ? type_unqualified(type_strip_aligned(types, record)) : 0;
    bool valid = bare != 0 && type_kind(types, bare) == BUSTER_TYPE_KIND_STRUCT && (type_qualifiers(record) & BUSTER_TYPE_VOLATILE) == 0 &&
                 type_size(types, bare) != 0;
    const uint32_t tag = valid ? check_input_tag_of(types, bare) : 0;
    valid = valid && tag != 0 && tag < types->tags.count && types->tags.member_count[tag] != 0;
    const uint32_t begin = valid ? types->tags.member_begin[tag] : 0;
    const uint32_t members = valid ? types->tags.member_count[tag] : 0;
    for (uint32_t m = 0; valid && m < members; m += 1)
    {
        const TypeId member = types->members.type[begin + m];
        uint32_t width = 0;
        bool is_signed = false;
        valid = (types->members.flags[begin + m] & BUSTER_TYPE_MEMBER_BIT_FIELD) == 0 && type_is_valid(types, member) &&
                (type_qualifiers(member) & BUSTER_TYPE_VOLATILE) == 0 &&
                (check_literal_table_member_floating(member) ||
                 (type_kind(types, member) == BUSTER_TYPE_KIND_INTEGER && type_unqualified(member) != BUSTER_TYPE_BOOL &&
                  check_action_integer_type(types, member, &width, &is_signed) && (width == 8 || width == 16 || width == 32 || width == 64)));
    }
    *first = begin;
    *count = members;
    return valid;
}

// A floating member's column of a table of records: `elements` numbers, member `m` of each `members` in `numbers`, each
// spelled in place (check_literal_table_element) and converted 16 at a time, float and double by the floating table's
// batch (check_literal_table_floating_batch), long double by its value's x87 bytes (check_data_float_bytes, its six
// padding bytes zero, as the static writer leaves them), then stored at `offset` in its element's `size` bytes.
static bool check_literal_table_record_floating(CheckInputReader* reader, CheckLiteralTableSource* source, const uint32_t* numbers, uint32_t elements,
                                                uint32_t members, uint32_t m, TypeId type, uint64_t size, uint64_t offset, uint8_t* payload)
{
    const uint8_t* kinds = reader->parser->tokens.kinds;
    const TypeId base = type_unqualified(type);
    const uint32_t unit = base == BUSTER_TYPE_FLOAT ? 4 : base == BUSTER_TYPE_DOUBLE ? 8 : 16;
    const uint32_t width = base == BUSTER_TYPE_FLOAT ? 32 : 64;
    uint32_t tokens[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    const uint8_t* spellings[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    uint32_t lengths[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    uint8_t values[BUSTER_CHECK_LITERAL_TABLE_BATCH * 16];
    bool valid = offset <= size && unit <= size - offset;
    for (uint32_t element = 0; valid && element < elements; element += BUSTER_CHECK_LITERAL_TABLE_BATCH)
    {
        const uint32_t batch = elements - element < BUSTER_CHECK_LITERAL_TABLE_BATCH ? elements - element : BUSTER_CHECK_LITERAL_TABLE_BATCH;
        const uint64_t mark = reader->scratch->length;
        for (uint32_t k = 0; valid && k < batch; k += 1)
        {
            uint32_t category = 0;
            tokens[k] = numbers[(uint64_t)(element + k) * members + m];
            valid = check_literal_table_element(reader, source, tokens[k], width, false, &spellings[k], &lengths[k], &category);
        }
        if (valid && base != BUSTER_TYPE_LONG_DOUBLE)
        {
            valid = check_literal_table_floating_batch(reader, tokens, spellings, lengths, 0, batch, type, width, values);
        }
        for (uint32_t k = 0; valid && base == BUSTER_TYPE_LONG_DOUBLE && k < batch; k += 1)
        {
            long double number = 0;
            const uint64_t value_mark = reader->scratch->length;
            valid = check_literal_table_floating_number(reader, spellings[k], lengths[k], kinds[tokens[k] - 1] == PARSE_KIND_MINUS, type, &number);
            arena_pop_to(reader->scratch, value_mark);
            memset(values + (uint64_t)k * unit, 0, unit);
            check_data_float_bytes(values + (uint64_t)k * unit, BUSTER_TYPE_LONG_DOUBLE, number);
        }
        for (uint32_t k = 0; valid && k < batch; k += 1)
        {
            memcpy(payload + (uint64_t)(element + k) * size + offset, values + (uint64_t)k * unit, unit);
        }
        arena_pop_to(reader->scratch, mark);
    }
    return valid;
}

// A table of records' payload: the `count` numbers of [begin, end), `members` an element, each converted at its member's
// type and stored at its member's offset in its element's `size` bytes; the padding stays zero. One member at a time, its
// numbers gathered across elements into the batches the scalar tables convert: an integer's check_literal_table_batch, a
// floating one's check_literal_table_record_floating.
static bool check_literal_table_records_fill(CheckInputReader* reader, uint32_t begin, uint32_t end, uint32_t count, uint32_t first, uint32_t members,
                                             uint64_t size, uint8_t* payload)
{
    const Parser* parser = reader->parser;
    const uint64_t mark = reader->scratch->length;
    uint32_t* numbers = BUSTER_ARENA_PUSH_ARRAY(reader->scratch, uint32_t, count);
    reader->output->resource |= numbers == NULL;
    bool valid = numbers != NULL;
    uint32_t found = 0;
    for (uint32_t token = begin; valid && token < end; token += 1)
    {
        if (parser->tokens.kinds[token] == PARSE_KIND_NUMBER)
        {
            valid = found < count;
            numbers[valid ? found : 0] = token;
            found += 1;
        }
    }
    valid = valid && found == count && count % members == 0;
    CheckLiteralTableSource source = { 0 };
    if (valid)
    {
        source = check_literal_table_span(reader, begin, end);
    }
    const uint32_t elements = valid ? count / members : 0;
    for (uint32_t m = 0; valid && m < members; m += 1)
    {
        const TypeId type = reader->types->members.type[first + m];
        // The type table retains layout offsets in bits; the immutable payload is addressed in bytes.
        const uint64_t bits = reader->types->members.offset[first + m];
        const uint64_t offset = bits / 8;
        uint32_t width = 0;
        bool is_signed = false;
        if (check_literal_table_member_floating(type))
        {
            valid = bits % 8 == 0 && check_literal_table_record_floating(reader, &source, numbers, elements, members, m, type, size, offset, payload);
        }
        else
        {
            valid = bits % 8 == 0 && check_action_integer_type(reader->types, type, &width, &is_signed) && offset <= size && width / 8 <= size - offset;
        }
        uint32_t tokens[BUSTER_CHECK_LITERAL_TABLE_BATCH];
        uint8_t values[BUSTER_CHECK_LITERAL_TABLE_BATCH * 8];
        for (uint32_t element = 0; valid && width != 0 && element < elements; element += BUSTER_CHECK_LITERAL_TABLE_BATCH)
        {
            const uint32_t batch = elements - element < BUSTER_CHECK_LITERAL_TABLE_BATCH ? elements - element : BUSTER_CHECK_LITERAL_TABLE_BATCH;
            for (uint32_t k = 0; k < batch; k += 1)
            {
                tokens[k] = numbers[(uint64_t)(element + k) * members + m];
            }
            valid = check_literal_table_batch(reader, &source, tokens, batch, width, is_signed, values);
            for (uint32_t k = 0; valid && k < batch; k += 1)
            {
                memcpy(payload + (uint64_t)(element + k) * size + offset, values + (uint64_t)k * (width / 8), width / 8);
            }
        }
    }
    arena_pop_to(reader->scratch, mark);
    return valid;
}

// A table of short rows' payload (#1383): the `count` numbers' values, converted densely into `dense` `unit` bytes each,
// copied row by row to their rows' starts, `columns` elements apart, in the zeroed `payload`, whose short rows' tails stay
// zero. Each row's numbers are those between its braces (check_literal_table_rows has proven the grammar).
static void check_literal_table_rows_spread(const uint8_t* kinds, uint32_t begin, uint32_t end, uint64_t columns, uint32_t unit, const uint8_t* dense, uint8_t* payload)
{
    uint64_t at = 0;
    uint64_t row = 0;
    uint64_t row_begin = 0;
    for (uint32_t token = begin; token < end; token += 1)
    {
        const uint8_t kind = kinds[token];
        row_begin = kind == PARSE_KIND_L_BRACE ? at : row_begin;
        at += kind == PARSE_KIND_NUMBER;
        if (kind == PARSE_KIND_R_BRACE)
        {
            memcpy(payload + row * columns * unit, dense + row_begin * unit, (at - row_begin) * unit);
            row += 1;
        }
    }
}

static bool check_input_literal_table_prepare(CheckInputReader* reader, uint32_t assignment)
{
    CheckInput* input = reader->output;
    const Parser* parser = reader->parser;
    const uint32_t declaration = reader->initializer_declarations[assignment];
    const uint32_t begin = check_sparse_get(input->initializer_begins, declaration);
    const uint32_t end = check_sparse_get(input->initializer_ends, declaration);
    TypeId type = reader->declared_types[declaration];
    const uint32_t kind = type_kind(reader->types, type);
    // A block-scope static (#1383) has a file-scope table's grammar and payload; its object keeps its block-scope name and
    // no linkage. Only the source-order reader takes it: the tables are kept in declaration order for the initializers'
    // merge (check_initializers), which a deferred unit's lanes, whose tables aren't the top level's, would break.
    const bool block_static = reader->function_body != BUSTER_CHECK_NONE && reader->deferred == NULL && !reader->lane &&
                              check_input_bit(input->declaration_bits, declaration, BUSTER_CHECK_BITS_STATIC) &&
                              !check_input_bit(input->declaration_bits, declaration, BUSTER_CHECK_BITS_THREAD_LOCAL);
    bool eligible = !reader->literal_tables_disabled && (reader->function_body == BUSTER_CHECK_NONE || block_static) &&
                    !check_input_bit(input->declaration_bits, declaration, BUSTER_CHECK_BITS_COMPOUND) &&
                    (kind == BUSTER_TYPE_KIND_ARRAY || kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY) && begin < end && end <= parser->tokens.count &&
                    end - begin >= 2 * BUSTER_CHECK_LITERAL_TABLE_MINIMUM && parser->tokens.kinds[begin] == PARSE_KIND_L_BRACE &&
                    parser->tree.parents[begin] == end - 1 && parser->tokens.kinds[end - 1] == PARSE_KIND_R_BRACE;
    uint32_t width = 0;
    bool is_signed = false;
    const TypeId row = eligible ? type_element(reader->types, type) : 0;
    // An array of rows (#1383): its element a complete array of a scalar the table holds, `columns` of them each.
    const bool rows = row != 0 && type_kind(reader->types, row) == BUSTER_TYPE_KIND_ARRAY;
    // An array of records (#1383): its element a struct of integer and floating members (check_literal_table_record), a row
    // of them each.
    uint32_t record_first = 0;
    uint32_t record_members = 0;
    const bool records = row != 0 && !rows && check_literal_table_record(reader->types, row, &record_first, &record_members);
    const uint64_t columns = rows ? reader->types->types.extent[type_index(row)] : records ? record_members : 1;
    const TypeId element = rows ? type_element(reader->types, row) : row;
    const bool floating = element != 0 && (type_unqualified(element) == BUSTER_TYPE_FLOAT || type_unqualified(element) == BUSTER_TYPE_DOUBLE);
    if (eligible && records)
    {
        // Each member's width is its own (check_literal_table_records_fill); the struct's bytes are an element's.
        eligible = columns != 0;
    }
    else if (eligible)
    {
        width = floating ? (type_unqualified(element) == BUSTER_TYPE_FLOAT ? 32 : 64) : 0;
        eligible = ((type_qualifiers(row) | type_qualifiers(element)) & BUSTER_TYPE_VOLATILE) == 0 && columns != 0 &&
                   (floating || (type_kind(reader->types, element) == BUSTER_TYPE_KIND_INTEGER && type_unqualified(element) != BUSTER_TYPE_BOOL &&
                    check_action_integer_type(reader->types, element, &width, &is_signed) && (width == 8 || width == 16 || width == 32 || width == 64)));
    }
    // The outer array's elements: rows or records, or the flat table's numbers.
    uint64_t outer = 0;
    const uint32_t count = !eligible        ? 0 :
                           rows || records ? check_literal_table_rows(parser->tokens.kinds, begin + 1, end - 1, columns, records, &outer) :
                                             check_literal_table_shape(parser->tokens.kinds, begin + 1, end - 1);
    outer = rows || records ? outer : count;
    eligible = eligible && count >= BUSTER_CHECK_LITERAL_TABLE_MINIMUM &&
               (kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY || outer <= reader->types->types.extent[type_index(type)]);
    // Short rows (#1383) spread their densely converted values to their rows' starts; their tails, and records' padding,
    // are the zeroed payload's. Rows at most a quarter full keep the ordinary path, so that the payload is at most four
    // times the values.
    const bool spread = rows && (columns > count || (uint64_t)count != outer * columns);
    eligible = eligible && (!spread || (columns <= count && outer * columns / 4 <= count));
    const uint64_t mark = reader->arena->length;
    const uint64_t record_size = records ? type_size(reader->types, row) : 0;
    eligible = eligible && (!records || outer <= UINT64_MAX / record_size);
    const uint64_t bytes = records ? outer * record_size : rows ? outer * columns * (width / 8) : (uint64_t)count * (width / 8);
    uint8_t* payload = eligible ? BUSTER_ARENA_PUSH_ARRAY(reader->arena, uint8_t, bytes) : NULL;
    input->resource |= eligible && payload == NULL;
    if ((records || spread) && payload != NULL)
    {
        memset(payload, 0, bytes);
    }
    const uint64_t dense_mark = reader->scratch->length;
    uint8_t* dense = spread && payload != NULL ? BUSTER_ARENA_PUSH_ARRAY(reader->scratch, uint8_t, (uint64_t)count * (width / 8)) : payload;
    input->resource |= payload != NULL && dense == NULL;
    bool accepted = eligible && dense != NULL &&
                    (records    ? check_literal_table_records_fill(reader, begin + 1, end - 1, count, record_first, record_members, record_size, payload) :
                     !floating || check_literal_table_floating(reader, begin + 1, end - 1, count, element, width, dense));
    uint32_t tokens[BUSTER_CHECK_LITERAL_TABLE_BATCH];
    uint32_t batch = 0;
    uint32_t written = 0;
    CheckLiteralTableSource source = { 0 };
    if (accepted && !floating && !records)
    {
        source = check_literal_table_span(reader, begin + 1, end - 1);
    }
    for (uint32_t token = begin + 1; accepted && !floating && !records && token + 1 < end; token += 1)
    {
        if (parser->tokens.kinds[token] == PARSE_KIND_NUMBER)
        {
            tokens[batch] = token;
            batch += 1;
            if (batch == BUSTER_CHECK_LITERAL_TABLE_BATCH || written + batch == count)
            {
                uint8_t* destination = dense + (uint64_t)written * (width / 8);
                accepted = check_literal_table_batch(reader, &source, tokens, batch, width, is_signed, destination);
                written += batch;
                batch = 0;
            }
        }
    }
    if (accepted && spread)
    {
        check_literal_table_rows_spread(parser->tokens.kinds, begin + 1, end - 1, columns, width / 8, dense, payload);
    }
    arena_pop_to(reader->scratch, dense_mark);
    CheckInputLiteralTable* table = accepted ? BUSTER_ARENA_PUSH_ARRAY(reader->arena, CheckInputLiteralTable, 1) : NULL;
    input->resource |= accepted && table == NULL;
    accepted = accepted && table != NULL;
    if (accepted && kind == BUSTER_TYPE_KIND_INCOMPLETE_ARRAY)
    {
        type = check_input_type_result(reader, type_array(reader->types, type_element(reader->types, type), outer));
        accepted = type != 0;
    }
    if (accepted)
    {
        *table = (CheckInputLiteralTable){ .declaration = declaration };
        table->part = (CheckInitPart){ .kind = CHECK_INIT_BYTES, .type = type, .node = BUSTER_CHECK_NONE, .token = begin,
                                       .bytes = payload, .byte_count = bytes };
        table->plan = (CheckInitializer){ .type = type, .object_size = type_size(reader->types, type), .parts = &table->part,
                                        .count = 1, .status = CHECK_INIT_OK, .failed_token = BUSTER_CHECK_NONE, .warning_token = BUSTER_CHECK_NONE };
        if (input->literal_tables_last != NULL)
        {
            input->literal_tables_last->next = table;
        }
        else
        {
            input->literal_tables = table;
        }
        input->literal_tables_last = table;
        input->literal_table_count += 1;
        reader->declared_types[declaration] = type;
        reader->query_types[assignment] = type;
        if (check_input_linkage(reader->declaration_bits, declaration) != 0)
        {
            reader->linked_types[parser->tokens.names[declaration]] = type;
        }
        memset(reader->ignored + begin, 1, end - begin);
        reader->ignored[assignment] = true;
    }
    else
    {
        arena_pop_to(reader->arena, mark);
    }
    return accepted;
}
