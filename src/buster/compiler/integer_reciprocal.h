// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef BUSTER_COMPILER_INTEGER_RECIPROCAL_H
#define BUSTER_COMPILER_INTEGER_RECIPROCAL_H

#include <stdbool.h>
#include <stdint.h>

// A division by a constant as a multiplication by its reciprocal (Granlund and Montgomery, "Division by Invariant
// Integers using Multiplication", PLDI 1994), for N-bit words, N the width's bits:
// - unsigned: the quotient is the high N bits of the dividend, shifted right by `pre_shift`, times `multiplier`, shifted
//   right by `post_shift`. Where the multiplier needs N + 1 bits (`add`), `multiplier` is its low N bits and t that high
//   product: the quotient is (((n - t) >> 1) + t) >> (post_shift - 1), in which n - t can't borrow nor the sum carry.
// - signed, by the divisor's magnitude: the signed high product of the dividend and `multiplier`, plus the dividend where
//   the multiplier is 2^(N - 1) or more (`add`: `multiplier` is then negative as an N-bit number), shifted right
//   arithmetically by `post_shift`, plus one where that is negative, which makes the floor C's rounding toward zero; and
//   negated for a negative divisor.
typedef struct IntegerReciprocal IntegerReciprocal;
struct IntegerReciprocal
{
    uint64_t multiplier;
    uint8_t pre_shift;
    uint8_t post_shift;
    bool add;
};

// floor((2^power + addend) / divisor), for `power` at most 128 (2^128 as the largest 128-bit number plus one), `addend`
// below 2^127 and a nonzero divisor.
static inline unsigned __int128 integer_reciprocal_quotient_power(uint32_t power, unsigned __int128 addend, uint64_t divisor)
{
    const unsigned __int128 all = ~(unsigned __int128)0;
    return power < 128 ? (((unsigned __int128)1 << power) + addend) / divisor : all / divisor + (all % divisor + 1 + addend) / divisor;
}

// Granlund and Montgomery's CHOOSE_MULTIPLIER (their Figure 6.2) for a divisor of at least 3 that isn't a power of two, an
// N-bit word and dividends of `precision` bits: the multiplier, below 2^(N + 1) (and below 2^N for a precision below N),
// and its shift.
static inline unsigned __int128 integer_reciprocal_multiplier(uint64_t divisor, uint32_t bits, uint32_t precision, uint8_t* post_shift)
{
    const uint32_t log = 64 - (uint32_t)__builtin_clzll(divisor - 1);
    unsigned __int128 low = integer_reciprocal_quotient_power(bits + log, 0, divisor);
    unsigned __int128 high = integer_reciprocal_quotient_power(bits + log, (unsigned __int128)1 << (bits + log - precision), divisor);
    uint32_t shift = log;
    while ((low >> 1) < (high >> 1) && shift > 0)
    {
        low >>= 1;
        high >>= 1;
        shift -= 1;
    }
    *post_shift = (uint8_t)shift;
    return high;
}

// Unsigned division by a nonzero non-power of two in a word of 32 or 64 bits.
static inline IntegerReciprocal integer_reciprocal_unsigned(uint64_t divisor, uint32_t bits)
{
    const unsigned __int128 word = (unsigned __int128)1 << bits;
    IntegerReciprocal result = { 0 };
    unsigned __int128 multiplier = integer_reciprocal_multiplier(divisor, bits, bits, &result.post_shift);
    // An even divisor whose multiplier needs N + 1 bits: the dividend shifted right by the divisor's zero bits, whose
    // odd part's multiplier then fits N bits (their Figure 6.2's retry).
    const uint32_t zeros = (uint32_t)__builtin_ctzll(divisor);
    if (multiplier >= word && zeros != 0)
    {
        multiplier = integer_reciprocal_multiplier(divisor >> zeros, bits, bits - zeros, &result.post_shift);
        result.pre_shift = (uint8_t)zeros;
    }
    result.add = multiplier >= word;
    result.multiplier = (uint64_t)(multiplier & (word - 1));
    return result;
}

#endif
