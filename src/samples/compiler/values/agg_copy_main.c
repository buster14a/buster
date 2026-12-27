// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for agg_copy.c (#5287): prints every result so the values suite compares wavefront against clang.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define AC_SIZES(X) X(8) X(12) X(16) X(17) X(24) X(31) X(32) X(40) X(48) X(56) X(63) X(64) X(65) X(72)

#define AC_DECL(N)                         \
    uint64_t ac_copy_##N(unsigned seed);   \
    uint64_t ac_call_##N(unsigned seed);   \
    uint64_t ac_zero_##N(unsigned seed);
AC_SIZES(AC_DECL)

uint64_t ac_zero_big(void);
__int128 ac_i128(__int128* p, __int128 q);
long double ac_ldouble(long double* p, long double q);

// Leaves nonzero bytes in the stack below the caller, where the next call's locals will be.
static void ac_dirty_stack(void)
{
    volatile unsigned char junk[4096];
    memset((void*)junk, 0xC3, sizeof(junk));
}

int main(void)
{
#define AC_RUN(N)                                                                                    \
    for (unsigned seed = 1u; seed < 4u; seed += 1u)                                                  \
    {                                                                                                \
        ac_dirty_stack();                                                                            \
        const uint64_t c = ac_copy_##N(seed);                                                        \
        ac_dirty_stack();                                                                            \
        const uint64_t a = ac_call_##N(seed);                                                        \
        ac_dirty_stack();                                                                            \
        const uint64_t z = ac_zero_##N(seed);                                                        \
        printf("%2u seed %u copy %016llx call %016llx zero %016llx\n", (unsigned)(N), seed,          \
               (unsigned long long)c, (unsigned long long)a, (unsigned long long)z);                 \
    }
    AC_SIZES(AC_RUN)
    ac_dirty_stack();
    printf("zero_big %016llx\n", (unsigned long long)ac_zero_big());
    __int128 p = ((__int128)0x0123456789ABCDEFLL << 64) | 0x0FEDCBA987654321ULL;
    const __int128 r = ac_i128(&p, (__int128)0x55);
    printf("i128 %016llx%016llx %016llx%016llx\n", (unsigned long long)(r >> 64), (unsigned long long)r,
           (unsigned long long)(p >> 64), (unsigned long long)p);
    long double l = 1.5L;
    const long double m = ac_ldouble(&l, 0.25L);
    printf("ldouble %.21Lg %.21Lg\n", m, l);
    return 0;
}
