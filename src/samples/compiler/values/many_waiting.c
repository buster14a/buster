// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// 81 functions that wait until something names them, each named by the one before it, whose sizes need the general evaluator of constants. The file is
// small: a larger one has the list of the waiting functions elsewhere.
#define W(n, next) \
    static inline int w##n(int a) \
    { \
        char b[(a & 3) + 1]; \
        char(*p)[sizeof b + (n & (int)(63.0))]; \
        return (int)sizeof *p + next(a + 1); \
    }
static inline int last(int a)
{
    return a;
}
#define ROW(n, next) W(n##8, next) W(n##7, w##n##8) W(n##6, w##n##7) W(n##5, w##n##6) W(n##4, w##n##5) W(n##3, w##n##4) W(n##2, w##n##3) W(n##1, w##n##2)
ROW(19, last)
ROW(18, w191)
ROW(17, w181)
ROW(16, w171)
ROW(15, w161)
ROW(14, w151)
ROW(13, w141)
ROW(12, w131)
ROW(11, w121)
ROW(10, w111)

// The second list of parameters is read again from tokens that were kept, with constants in its sizes.
int kept_sizes(int, ...);
static inline int sizes(int n, int (*a)[n], __typeof__(char[sizeof *a]) *c, int (*d)[n + 4])
{
    return (int)(sizeof *a * 10000u + sizeof *c * 100u + sizeof *d);
}

int many_waiting(int a)
{
    return w101(a);
}

int waiting_sizes(void)
{
    return kept_sizes(1, sizes(6, 0, 0, 0));
}
