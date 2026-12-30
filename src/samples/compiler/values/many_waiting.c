// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// WAITING functions that wait until something names them, each named by the one before it, whose sizes need the general evaluator of constants. From
// 64 on the compiler has an index of them. In a file as small as this one it once lay where the constants are computed.
#ifndef WAITING
#define WAITING 81
#endif
#define W(n, next) \
    static inline int w##n(int a) \
    { \
        char b[(a & 3) + 1]; \
        char(*p)[sizeof b + (n & (int)(63.0))]; \
        return (int)sizeof *p + next(a + 1); \
    }
#define ROW(n, next) W(n##8, next) W(n##7, w##n##8) W(n##6, w##n##7) W(n##5, w##n##6) W(n##4, w##n##5) W(n##3, w##n##4) W(n##2, w##n##3) W(n##1, w##n##2)
static inline int last(int a)
{
    return a;
}
ROW(17, last)
ROW(16, w171)
ROW(15, w161)
ROW(14, w151)
ROW(13, w141)
ROW(12, w131)
ROW(11, w121)
W(26, w111)
W(25, w26)
W(24, w25)
W(23, w24)
W(22, w23)
W(21, w22) // the 63rd
#define FIRST w21
#if WAITING > 63
W(27, w21)
#undef FIRST
#define FIRST w27
#endif
#if WAITING > 64
W(28, w27)
#undef FIRST
#define FIRST w28
#endif
#if WAITING > 65
ROW(19, w28)
ROW(18, w191)
#undef FIRST
#define FIRST w181
#endif

int many_waiting(int a)
{
    return FIRST(a);
}
