// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: the generic bit builtins of constants, folded as clang's evaluator folds them (a _Static_assert's too, of
// c_check_builtin_bits_test.c's checks), each builtin and type of 64 bits or fewer. run's value is clang -O0's.

_Static_assert(__builtin_clzg(0u, 5) == 5 && __builtin_stdc_bit_ceil(0x80000001u) == 0 && __builtin_stdc_rotate_left((unsigned char)1, -1) == 0x80 &&
               __builtin_bitreverseg((signed char)1) == -128 && __builtin_bswapg((unsigned short)0x1234) == 0x3412, "");
#define U5(x) ((unsigned _BitInt(5))(x))
#define U37(x) ((unsigned _BitInt(37))(x))
long run(long x)
{
    const long table[] = {
    __builtin_popcountg(0x1234u), __builtin_popcountg((unsigned long)-1), __builtin_popcountg((_Bool)1), __builtin_popcountg(U37(0x123456789)),
    __builtin_clzg(0x10u), __builtin_clzg((unsigned char)3), __builtin_clzg(0u, -7), __builtin_clzg(U5(1)), __builtin_ctzg(0x100ul), __builtin_ctzg(0ul, 99), __builtin_ctzg(U37(0x1000000000)),
    __builtin_clzs(0x80), __builtin_ctzs(0x80), __builtin_bitreverseg(0x1u), __builtin_bitreverseg((short)1), __builtin_bitreverseg(U5(3)), __builtin_bitreverseg((_Bool)1),
    __builtin_bswapg(0x11223344u), __builtin_bswapg((unsigned char)0xab), __builtin_bswapg((long)0x0102030405060708), __builtin_bswapg((_Bool)1),
    __builtin_stdc_leading_zeros(0x0fu), __builtin_stdc_leading_ones((unsigned char)0xf0), __builtin_stdc_trailing_zeros(0ul), __builtin_stdc_trailing_ones(U37(7)),
    __builtin_stdc_first_leading_zero((unsigned short)0xffff), __builtin_stdc_first_leading_one(U5(4)), __builtin_stdc_first_trailing_zero(0x7u), __builtin_stdc_first_trailing_one(0u),
    __builtin_stdc_count_zeros(U37(0)), __builtin_stdc_count_ones(0xf0f0u), __builtin_stdc_has_single_bit(64u), __builtin_stdc_has_single_bit(65u), __builtin_stdc_bit_width(U5(31)),
    __builtin_stdc_bit_floor(0x1234u), __builtin_stdc_bit_floor(0u), __builtin_stdc_bit_ceil(0x1234ul), __builtin_stdc_bit_ceil(U37(0x1000000001)), __builtin_stdc_bit_ceil(1u),
    __builtin_stdc_rotate_left(0x12345678u, 8), __builtin_stdc_rotate_right(0x12345678u, -8), __builtin_stdc_rotate_left(U37(5), 40), __builtin_stdc_rotate_right(U5(1), (_Bool)1),
    __builtin_stdc_rotate_left((unsigned char)0x81, (unsigned _BitInt(9))300),
    };
    long h = x;
    for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]); i += 1)
    {
        h = h * 31 + table[i];
    }
    return h;
}
