// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A bit-field as the condition of `if`, `while`, `for` and `do` (#6260), of each width: a test of its low 32 bits alone takes
// a field for zero that isn't. The fields begin a unit, end one, or lie at bit 3 of a packed struct, where a type word holds
// the width in another form. bitfield_cond_main.c sets each bit alone, no bit and every bit, in memory of zeros and of ones,
// and prints what each condition decided.

struct BcCase
{
    void (*set)(void* memory, long value);
    int (*test)(const void* memory);
    int width;
};

#define BC_FUNCTIONS(NAME) \
    static void bc_set_##NAME(void* memory, long value) \
    { \
        ((struct NAME*)memory)->f = value; \
    } \
    static int bc_test_##NAME(const void* memory) \
    { \
        const struct NAME* const p = memory; \
        int result = 0; \
        if (p->f) \
        { \
            result |= 1; \
        } \
        while (p->f) \
        { \
            result |= 2; \
            break; \
        } \
        for (; p->f;) \
        { \
            result |= 4; \
            break; \
        } \
        do \
        { \
            result += 8; \
            if (result >= 16) \
            { \
                break; \
            } \
        } while (p->f); \
        if (result, p->f) \
        { \
            result |= 32; \
        } \
        if (!p->f) \
        { \
            result |= 64; \
        } \
        return result; \
    }

#define BC_FIRST(SIGN, TYPE, W) \
    struct First_##SIGN##_##TYPE##_##W \
    { \
        SIGN TYPE f : W; \
    }; \
    BC_FUNCTIONS(First_##SIGN##_##TYPE##_##W)
#define BC_LAST(SIGN, TYPE, W) \
    struct Last_##SIGN##_##TYPE##_##W \
    { \
        SIGN TYPE before : 64 - W; \
        SIGN TYPE f : W; \
    }; \
    BC_FUNCTIONS(Last_##SIGN##_##TYPE##_##W)
#define BC_PACKED(SIGN, TYPE, W) \
    struct __attribute__((packed)) Packed_##SIGN##_##TYPE##_##W \
    { \
        unsigned char before : 3; \
        SIGN TYPE f : W; \
    }; \
    BC_FUNCTIONS(Packed_##SIGN##_##TYPE##_##W)

#define BC_WIDTHS_32(X, S, T) \
    X(S, T, 1) X(S, T, 2) X(S, T, 3) X(S, T, 4) X(S, T, 5) X(S, T, 6) X(S, T, 7) X(S, T, 8) \
    X(S, T, 9) X(S, T, 10) X(S, T, 11) X(S, T, 12) X(S, T, 13) X(S, T, 14) X(S, T, 15) X(S, T, 16) \
    X(S, T, 17) X(S, T, 18) X(S, T, 19) X(S, T, 20) X(S, T, 21) X(S, T, 22) X(S, T, 23) X(S, T, 24) \
    X(S, T, 25) X(S, T, 26) X(S, T, 27) X(S, T, 28) X(S, T, 29) X(S, T, 30) X(S, T, 31) X(S, T, 32)
#define BC_WIDTHS_63(X, S, T) \
    BC_WIDTHS_32(X, S, T) \
    X(S, T, 33) X(S, T, 34) X(S, T, 35) X(S, T, 36) X(S, T, 37) X(S, T, 38) X(S, T, 39) X(S, T, 40) \
    X(S, T, 41) X(S, T, 42) X(S, T, 43) X(S, T, 44) X(S, T, 45) X(S, T, 46) X(S, T, 47) X(S, T, 48) \
    X(S, T, 49) X(S, T, 50) X(S, T, 51) X(S, T, 52) X(S, T, 53) X(S, T, 54) X(S, T, 55) X(S, T, 56) \
    X(S, T, 57) X(S, T, 58) X(S, T, 59) X(S, T, 60) X(S, T, 61) X(S, T, 62) X(S, T, 63)
#define BC_WIDTHS_64(X, S, T) \
    BC_WIDTHS_63(X, S, T) \
    X(S, T, 64)

BC_WIDTHS_32(BC_FIRST, signed, int)
BC_WIDTHS_32(BC_FIRST, unsigned, int)
BC_WIDTHS_64(BC_FIRST, signed, long)
BC_WIDTHS_64(BC_FIRST, unsigned, long)
BC_WIDTHS_63(BC_LAST, signed, long)
BC_WIDTHS_63(BC_LAST, unsigned, long)
BC_WIDTHS_64(BC_PACKED, signed, long)
BC_WIDTHS_64(BC_PACKED, unsigned, long)

#define BC_ROW(NAME, W) { bc_set_##NAME, bc_test_##NAME, W },
#define BC_ROW_FIRST(SIGN, TYPE, W) BC_ROW(First_##SIGN##_##TYPE##_##W, W)
#define BC_ROW_LAST(SIGN, TYPE, W) BC_ROW(Last_##SIGN##_##TYPE##_##W, W)
#define BC_ROW_PACKED(SIGN, TYPE, W) BC_ROW(Packed_##SIGN##_##TYPE##_##W, W)

const struct BcCase bc_cases[] = {
    BC_WIDTHS_32(BC_ROW_FIRST, signed, int)
    BC_WIDTHS_32(BC_ROW_FIRST, unsigned, int)
    BC_WIDTHS_64(BC_ROW_FIRST, signed, long)
    BC_WIDTHS_64(BC_ROW_FIRST, unsigned, long)
    BC_WIDTHS_63(BC_ROW_LAST, signed, long)
    BC_WIDTHS_63(BC_ROW_LAST, unsigned, long)
    BC_WIDTHS_64(BC_ROW_PACKED, signed, long)
    BC_WIDTHS_64(BC_ROW_PACKED, unsigned, long)
};
const int bc_case_count = sizeof(bc_cases) / sizeof(bc_cases[0]);
