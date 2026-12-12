// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: the generic bit builtins (c_check_builtin_bits_test.c's host oracle in main_unit_check_builtins.c) of runtime
// values: popcountg, clzg and ctzg (with and without their result for zero), bitreverseg, bswapg, the stdc ones and the
// rotations by counts of every integer type, of _Bool, the unsigned types, unsigned __int128 and unsigned _BitInts of 1
// to 128 bits; bitreverseg and bswapg of the signed ones. run's value is clang -O0's.

typedef unsigned __int128 u128;

#define MIX(v) h = h * 1000003u + (u128)(v);

#define ROTATE(T, x, c)                       \
    MIX(__builtin_stdc_rotate_left((T)(x), c)) \
    MIX(__builtin_stdc_rotate_right((T)(x), c))

#define ROTATIONS(T, x, k)                                                         \
    ROTATE(T, x, (int)(k))                                                         \
    ROTATE(T, x, (unsigned char)(k))                                               \
    ROTATE(T, x, (long long)(k))                                                   \
    ROTATE(T, x, (__int128)(((u128)(unsigned long long)(k) << 70) + (u128)(k)))    \
    ROTATE(T, x, (__int128)(k))                                                    \
    ROTATE(T, x, (_BitInt(5))(k))                                                  \
    ROTATE(T, x, (unsigned _BitInt(9))(k))                                         \
    ROTATE(T, x, (_Bool)(k))

#define STDC(x)                                      \
    MIX(__builtin_stdc_leading_zeros(x))             \
    MIX(__builtin_stdc_leading_ones(x))              \
    MIX(__builtin_stdc_trailing_zeros(x))            \
    MIX(__builtin_stdc_trailing_ones(x))             \
    MIX(__builtin_stdc_first_leading_zero(x))        \
    MIX(__builtin_stdc_first_leading_one(x))         \
    MIX(__builtin_stdc_first_trailing_zero(x))       \
    MIX(__builtin_stdc_first_trailing_one(x))        \
    MIX(__builtin_stdc_count_zeros(x))               \
    MIX(__builtin_stdc_count_ones(x))                \
    MIX(__builtin_stdc_has_single_bit(x))            \
    MIX(__builtin_stdc_bit_width(x))                 \
    MIX(__builtin_stdc_bit_floor(x))                 \
    MIX(__builtin_stdc_bit_ceil(x))

#define NO_STDC(x)
#define SWAP(x) MIX(__builtin_bswapg(x))
#define NO_SWAP(x)

#define UNSIGNED(T, name, SWAPS, STDCS)                                                     \
    static __attribute__((noinline)) u128 name(u128 a, long k, int fallback)                \
    {                                                                                       \
        const T x = (T)a;                                                                   \
        u128 h = 0;                                                                         \
        MIX(__builtin_popcountg(x))                                                         \
        MIX(__builtin_clzg(x, fallback))                                                    \
        MIX(__builtin_ctzg(x, fallback))                                                    \
        MIX(x != 0 ? __builtin_clzg(x) + 1000 * __builtin_ctzg(x) : 7)                     \
        MIX(__builtin_bitreverseg(x))                                                       \
        SWAPS(x)                                                                            \
        STDCS(x)                                                                            \
        ROTATIONS(T, x, k)                                                                  \
        return h;                                                                           \
    }

#define SIGNED(T, name, SWAPS)                                      \
    static __attribute__((noinline)) u128 name(u128 a)              \
    {                                                               \
        const T x = (T)a;                                           \
        u128 h = 0;                                                 \
        MIX(__builtin_bitreverseg(x))                               \
        SWAPS(x)                                                    \
        return h;                                                   \
    }

UNSIGNED(_Bool, u_bool, SWAP, NO_STDC)
UNSIGNED(unsigned char, u_char, SWAP, STDC)
UNSIGNED(unsigned short, u_short, SWAP, STDC)
UNSIGNED(unsigned int, u_int, SWAP, STDC)
UNSIGNED(unsigned long, u_long, SWAP, STDC)
UNSIGNED(unsigned __int128, u_int128, SWAP, STDC)
UNSIGNED(unsigned _BitInt(1), u1, SWAP, STDC)
UNSIGNED(unsigned _BitInt(2), u2, NO_SWAP, STDC)
UNSIGNED(unsigned _BitInt(5), u5, NO_SWAP, STDC)
UNSIGNED(unsigned _BitInt(37), u37, NO_SWAP, STDC)
UNSIGNED(unsigned _BitInt(48), u48, SWAP, STDC)
UNSIGNED(unsigned _BitInt(64), u64, SWAP, STDC)
UNSIGNED(unsigned _BitInt(65), u65, NO_SWAP, STDC)
UNSIGNED(unsigned _BitInt(100), u100, NO_SWAP, STDC)
UNSIGNED(unsigned _BitInt(112), u112, SWAP, STDC)
UNSIGNED(unsigned _BitInt(128), u128b, SWAP, STDC)
SIGNED(signed char, s_char, SWAP)
SIGNED(short, s_short, SWAP)
SIGNED(int, s_int, SWAP)
SIGNED(long, s_long, SWAP)
SIGNED(__int128, s_int128, SWAP)
SIGNED(_BitInt(2), s2, NO_SWAP)
SIGNED(_BitInt(7), s7, NO_SWAP)
SIGNED(_BitInt(48), s48, SWAP)
SIGNED(_BitInt(100), s100, NO_SWAP)
SIGNED(_BitInt(128), s128, SWAP)

long run(long x)
{
    static const long counts[10] = { -3, 0, 1, 7, 64, 100, -129, 37, 127, -1 };
    const u128 seed = ((u128)(unsigned long)(x * 0x5851f42d4c957f2dL + 0x14057b7ef767814fL) << 64) | (unsigned long)(x * 0x2545f4914f6cdd1dL);
    const u128 values[10] = { 0, ~(u128)0, 1, (u128)1 << 127, seed, seed >> 61, seed << 67, (u128)0x8000000000000000ul, 3, ((u128)1 << 100) - 1 };
    u128 h = 0;
    for (int i = 0; i < 10; i += 1)
    {
        for (int j = 0; j < 10; j += 3)
        {
            const u128 v = values[i] >> (j * 9);
            const long k = counts[(i + j) % 10];
            const int fallback = i - j - 4;
            h = h * 31 + u_bool(v, k, fallback) + u_char(v, k, fallback) + u_short(v, k, fallback) * 3 + u_int(v, k, fallback) * 5;
            h = h * 31 + u_long(v, k, fallback) + u_int128(v, k, fallback) * 3 + u1(v, k, fallback) * 5 + u2(v, k, fallback) * 7;
            h = h * 31 + u5(v, k, fallback) + u37(v, k, fallback) * 3 + u48(v, k, fallback) * 5 + u64(v, k, fallback) * 7;
            h = h * 31 + u65(v, k, fallback) + u100(v, k, fallback) * 3 + u112(v, k, fallback) * 5 + u128b(v, k, fallback) * 7;
            h = h * 31 + s_char(v) + s_short(v) * 3 + s_int(v) * 5 + s_long(v) * 7 + s_int128(v) * 11;
            h = h * 31 + s2(v) + s7(v) * 3 + s48(v) * 5 + s100(v) * 7 + s128(v) * 11;
        }
    }
    return (long)(h ^ (h >> 64));
}
