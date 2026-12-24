// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Values that a second return needs, in functions where the code behind the first one has no use for them (#6090): their places in
// the frame must not be given to others. Once with a name that compilers know, and once where only the declaration says that the
// function returns twice.
#include <setjmp.h>

extern int rt_mark(jmp_buf env) __attribute__((returns_twice));
extern int rt_id(int x);
extern int rt_use(int a, int b, int c, int d);
static jmp_buf rt_env;

#define BODY(mark) \
    const int a = rt_id(x), b = rt_id(x + 1), c = rt_id(x + 2), d = rt_id(x + 3), e = rt_id(x + 4); \
    const int f = rt_id(x + 5), g = rt_id(x + 6), h = rt_id(x + 7), i = rt_id(x + 8), j = rt_id(x + 9); \
    const int r = mark(rt_env); \
    if (r != 0) \
    { \
        return rt_use(a, b, c, d) * 2 + rt_use(e, f, g, h) + rt_use(i, j, 0, 0) + r; \
    } \
    const int m = rt_id(x + 100), n = rt_id(x + 101), o = rt_id(x + 102), p = rt_id(x + 103), q = rt_id(x + 104); \
    const int s = rt_id(x + 105), t = rt_id(x + 106), u = rt_id(x + 107), v = rt_id(x + 108), w = rt_id(x + 109); \
    longjmp(rt_env, rt_use(m, n, o, p) - rt_use(q, s, t, u) + rt_use(v, w, 0, 0));

int rt_known(int x)
{
    BODY(_setjmp)
}

int rt_declared(int x)
{
    BODY(rt_mark)
}
