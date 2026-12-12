// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: the generic overflow builtins of 128-bit operands into narrower results, as c_builtin_lower_test.c's oracle
// calls them (in main_unit_backend.c): signed and unsigned __int128 operands into every width of either signedness
// and into a _Bool (clang's i1: its lowest bit stored, overflow outside 0 and 1), and narrower operands into a _Bool,
// adding, subtracting and multiplying around each width's bounds. run's value is clang -O0's.
#include <stdint.h>

static uint64_t h;
static void mix(uint64_t v)
{
    h = (h ^ v) * 0x100000001b3ull;
}

#define NARROW(T, op)                                                                                                  \
    do                                                                                                                 \
    {                                                                                                                  \
        T d = 0;                                                                                                       \
        const int o = op(a, b, &d);                                                                                    \
        mix((uint64_t)o * 2 + (uint64_t)d);                                                                            \
        T e = 0;                                                                                                       \
        const int p = op(ua, ub, &e);                                                                                  \
        mix((uint64_t)p * 3 + (uint64_t)e);                                                                            \
    } while (0)

#define ALL(op)                                                                                                        \
    do                                                                                                                 \
    {                                                                                                                  \
        NARROW(_Bool, op);                                                                                             \
        NARROW(int8_t, op);                                                                                            \
        NARROW(uint8_t, op);                                                                                           \
        NARROW(int16_t, op);                                                                                           \
        NARROW(uint16_t, op);                                                                                          \
        NARROW(int32_t, op);                                                                                           \
        NARROW(uint32_t, op);                                                                                          \
        NARROW(int64_t, op);                                                                                           \
        NARROW(uint64_t, op);                                                                                          \
    } while (0)

long run(long x)
{
    h = 0xcbf29ce484222325ull;
    const __int128 values[] = { 0, 1, 2, -1, -2, 127, 128, -129, 255, 256, 65535, 65536, 0x7fffffff, (__int128)1 << 31, -((__int128)1 << 31) - 1,
                                0xffffffffull, (__int128)INT64_MAX, (__int128)INT64_MIN, (__int128)UINT64_MAX, (__int128)1 << 64,
                                (__int128)(((unsigned __int128)1 << 127) - 1), (__int128)((unsigned __int128)1 << 127), (__int128)x };
    const int count = (int)(sizeof(values) / sizeof(values[0]));
    for (int i = 0; i < count; i += 1)
    {
        for (int j = 0; j < count; j += 1)
        {
            const __int128 a = values[i];
            const __int128 b = values[(j + (int)(x & 7)) % count];
            const unsigned __int128 ua = (unsigned __int128)a;
            const unsigned __int128 ub = (unsigned __int128)b;
            ALL(__builtin_add_overflow);
            ALL(__builtin_sub_overflow);
            ALL(__builtin_mul_overflow);
            _Bool f = 0;
            mix((uint64_t)__builtin_sub_overflow((long)a, (int)b, &f) * 2 + f);
            mix((uint64_t)__builtin_mul_overflow((unsigned)a, (unsigned char)b, &f) * 2 + f);
        }
    }
    return (long)(h >> 1);
}
