// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #148's floating classes of a representation, as clang's code finds them: an IEEE float's or double's class, and an
// x87 long double's encodings by category with clang's answer for each FPClassTest mask (cbuiltin_float_lower_x87_class).
// Shared by the full pipeline's recipes (c_builtin_float_lower.c) and the tape path's (c_tape_builtins.c, #4252), which
// both index a table of 64 answers by six bits of the representation (cbuiltin_float_class_table). Pure: no recipe, no
// allocation. Include after c_builtin_catalog.c.
#ifndef BUSTER_C_BUILTIN_FLOAT_CLASSES_INCLUDED
#define BUSTER_C_BUILTIN_FLOAT_CLASSES_INCLUDED

// The x87's encodings, by category: each line of cbuiltin_float_lower_x87_class gives one, its exponent and significand.
typedef enum CBuiltinFloatX87Category
{
    CBUILTIN_FLOAT_X87_ZERO,
    CBUILTIN_FLOAT_X87_DENORMAL,
    CBUILTIN_FLOAT_X87_PSEUDO_DENORMAL,
    CBUILTIN_FLOAT_X87_NORMAL,
    CBUILTIN_FLOAT_X87_UNNORMAL,
    CBUILTIN_FLOAT_X87_INFINITY,
    CBUILTIN_FLOAT_X87_PSEUDO_INFINITY,
    CBUILTIN_FLOAT_X87_SIGNALING,
    CBUILTIN_FLOAT_X87_QUIET,
    CBUILTIN_FLOAT_X87_PSEUDO_NAN,
    CBUILTIN_FLOAT_X87_CATEGORIES,
} CBuiltinFloatX87Category;

// The FPClassTest masks that LLVM tests by the inverse when the inverse is one of these (TargetLowering's
// invertFPClassTestIfSimpler), and with a compare also those that hold infinities and both NaNs.
static uint32_t cbuiltin_float_lower_invert(uint32_t test, bool compare)
{
    const uint16_t simple[] = { 0x003, 0x001, 0x002, 0x204, 0x200, 0x004, 0x108, 0x100, 0x008, 0x090, 0x080, 0x010, 0x060, 0x040, 0x020, 0x1f8,
                                0x1c0, 0x038, 0x063, 0x0f0, 0x0f3 };
    const uint16_t with_nan[] = { 0x207, 0x203, 0x007 };
    const uint32_t inverted = ~test & 0x3ffu;
    uint32_t result = 0;
    for (uint32_t k = 0; k < (uint32_t)(sizeof(simple) / sizeof(simple[0])); k += 1)
    {
        result = inverted == simple[k] ? inverted : result;
    }
    for (uint32_t k = 0; compare && k < (uint32_t)(sizeof(with_nan) / sizeof(with_nan[0])); k += 1)
    {
        result = inverted == with_nan[k] ? inverted : result;
    }
    return result;
}

// llvm.is.fpclass's integer tests of an x87 encoding (LLVM's expandIS_FPCLASS): its fields' tests of each class the
// mask holds, but zero and subnormal together are a zero exponent (a pseudo-denormal among them), and both NaNs take the
// unsupported encodings and pseudo-denormals ((exponent == 0) == integer bit) too.
static bool cbuiltin_float_lower_x87_integer(uint32_t test, CBuiltinFloatX87Category category, bool negative)
{
    const uint16_t exponents[CBUILTIN_FLOAT_X87_CATEGORIES] = { 0, 0, 0, 0x3fff, 0x3fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff };
    const uint64_t significands[CBUILTIN_FLOAT_X87_CATEGORIES] =
    {
        0,
        1,
        UINT64_C(0x8000000000000000),
        UINT64_C(0x8000000000000000),
        UINT64_C(0x4000000000000000),
        UINT64_C(0x8000000000000000),
        0,
        UINT64_C(0x8000000000000001),
        UINT64_C(0xc000000000000000),
        UINT64_C(0x4000000000000000),
    };
    const uint64_t integer_bit = UINT64_C(0x8000000000000000);
    const uint64_t quiet = UINT64_C(0xc000000000000000);
    const uint32_t inverted_test = cbuiltin_float_lower_invert(test, false);
    const uint32_t mask = inverted_test != 0 ? inverted_test : test;
    const uint64_t m = significands[category];
    const uint32_t e = exponents[category];
    const bool integer = (m & integer_bit) != 0;
    const bool both = (mask & 0xf0u) == 0xf0u;
    const uint32_t rest = both ? mask & ~0xf0u : mask;
    const uint32_t zero = rest & 0x60u;
    const uint32_t subnormal = rest & 0x90u;
    const uint32_t infinity = rest & 0x204u;
    const uint32_t nan = rest & 0x3u;
    const uint32_t normal = rest & 0x108u;
    bool result = both && e == 0;
    result |= zero != 0 && e == 0 && m == 0 && (zero == 0x60u || (zero == 0x40u ? !negative : negative));
    result |= subnormal != 0 && e == 0 && m != 0 && m < integer_bit && (subnormal == 0x90u || (subnormal == 0x80u ? !negative : negative));
    result |= infinity != 0 && e == 0x7fff && m == integer_bit && (infinity == 0x204u || (infinity == 0x200u ? !negative : negative));
    result |= nan == 0x3u && ((e == 0x7fff && m > integer_bit) || integer == (e == 0));
    result |= nan == 0x2u && e == 0x7fff && m >= quiet;
    result |= nan == 0x1u && e == 0x7fff && m > integer_bit && m < quiet;
    result |= normal != 0 && e != 0 && e != 0x7fff && integer && (normal == 0x108u || (normal == 0x100u ? !negative : negative));
    return result != (inverted_test != 0);
}

// Clang 23's -O0 code of llvm.is.fpclass for an x87 encoding of `category` and sign (LLVM's expandIS_FPCLASS under x86's
// rules: SETOEQ and SETUNE aren't legal, fabs isn't free). Outside FENV_ACCESS, a mask that one quiet compare tests takes
// the x87's compare, which takes an unsupported encoding as unordered and a pseudo-denormal as the smallest normal's
// magnitude: NaNs alone (unordered), zeros or NaNs (x ueq 0), one infinity or NaNs (x ueq inf), zeros, subnormals or NaNs
// (fabs(x) ult smallest normal), or one of those masks' inverses; any other mask takes the integer tests. test-checker
// checks every mask and encoding against clang's code.
static bool cbuiltin_float_lower_x87_class(uint32_t test, CBuiltinFloatX87Category category, bool negative, bool strict)
{
    const bool unordered = category == CBUILTIN_FLOAT_X87_UNNORMAL || category >= CBUILTIN_FLOAT_X87_PSEUDO_INFINITY;
    // The magnitude's rank: zero, below the smallest normal, the smallest normal, above it, infinity.
    const uint32_t rank = category == CBUILTIN_FLOAT_X87_ZERO ? 0 : category == CBUILTIN_FLOAT_X87_DENORMAL ? 1 : category == CBUILTIN_FLOAT_X87_PSEUDO_DENORMAL ? 2 :
                          category == CBUILTIN_FLOAT_X87_NORMAL ? 3 : 4;
    const uint32_t inverted_test = cbuiltin_float_lower_invert(test, true);
    const bool inverted = inverted_test != 0;
    const uint32_t mask = inverted ? inverted_test : test;
    // The ordered compare's answer for the mask (the inverse's, negated), or the integer tests' (2).
    uint32_t result = 2;
    if (test == 0 || test == 0x3ffu)
    {
        result = test != 0;
    }
    else if (strict)
    {
        result = 2;
    }
    else if (mask == 0x63u)
    {
        result = inverted ? !unordered && rank != 0 : unordered || rank == 0;
    }
    else if (mask == 0x3u)
    {
        result = inverted ? !unordered : unordered;
    }
    else if (mask == 0x203u || mask == 0x7u)
    {
        const bool equal = !unordered && rank == 4 && negative == (mask == 0x7u);
        result = inverted ? !unordered && !equal : unordered || equal;
    }
    else if (mask == 0xf3u)
    {
        result = inverted ? !unordered && rank >= 2 : unordered || rank < 2;
    }
    const bool answer = result == 2 ? cbuiltin_float_lower_x87_integer(test, category, negative) : result != 0;
    return answer;
}


// The category of an x87 representation by the table's index bits (cbuiltin_float_class_table): its exponent zero (z)
// or all ones (x), its integer bit (i), its fraction below that bit zero (f) and its top fraction bit (q).
static CBuiltinFloatX87Category cbuiltin_float_x87_category(bool z, bool x, bool i, bool f, bool q)
{
    return z ? (i ? CBUILTIN_FLOAT_X87_PSEUDO_DENORMAL : f ? CBUILTIN_FLOAT_X87_ZERO : CBUILTIN_FLOAT_X87_DENORMAL) :
           x ? (i ? (f ? CBUILTIN_FLOAT_X87_INFINITY : q ? CBUILTIN_FLOAT_X87_QUIET : CBUILTIN_FLOAT_X87_SIGNALING) :
                    (f ? CBUILTIN_FLOAT_X87_PSEUDO_INFINITY : CBUILTIN_FLOAT_X87_PSEUDO_NAN)) :
           i ? CBUILTIN_FLOAT_X87_NORMAL : CBUILTIN_FLOAT_X87_UNNORMAL;
}

// A classification's table: bit z | x << 1 | i << 2 | f << 3 | q << 4 | s << 5 of it is its answer for a representation
// whose exponent is zero (z) or all ones (x), whose integer bit is set (i: a float's or double's implicit one), whose
// fraction below it is zero (f), whose top fraction bit is set (q) and whose sign is set (s). A float's or double's
// answer (`x87` false) is its class's FPClassTest bit in `class_mask`; an x87 one's is clang's
// (cbuiltin_float_lower_x87_class, `strict` under FENV_ACCESS).
static uint64_t cbuiltin_float_class_table(uint32_t class_mask, bool x87, bool strict)
{
    uint64_t table = 0;
    for (uint32_t index = 0; index < 64; index += 1)
    {
        const bool z = (index & 1) != 0;
        const bool x = (index & 2) != 0;
        const bool i = (index & 4) != 0;
        const bool f = (index & 8) != 0;
        const bool q = (index & 16) != 0;
        const bool s = (index & 32) != 0;
        // Combinations no representation has: both exponent extremes, a zero fraction with its top bit set.
        const bool possible = !(z && x) && !(f && q);
        const CBuiltinFloatX87Category category = cbuiltin_float_x87_category(z, x, i, f, q);
        // A float's or double's classes' FPClassTest bits, positive and negative, by category; none for an encoding they lack.
        const uint16_t positive[CBUILTIN_FLOAT_X87_CATEGORIES] = { 0x40, 0x80, 0, 0x100, 0, 0x200, 0, 0x1, 0x2, 0 };
        const uint16_t negative[CBUILTIN_FLOAT_X87_CATEGORIES] = { 0x20, 0x10, 0, 0x8, 0, 0x4, 0, 0x1, 0x2, 0 };
        const bool answer = x87 ? cbuiltin_float_lower_x87_class(class_mask, category, s, strict) : ((s ? negative[category] : positive[category]) & class_mask) != 0;
        table |= (uint64_t)(possible && answer) << index;
    }
    return table;
}

#endif
