// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))
#define CTX __attribute__((swift_context))
#define AX __attribute__((swift_async_context))
#define TAIL __attribute__((musttail)) return

struct Result { long values[5]; };
#define ARGS long a, long b, long c, long d, long e, long f, long g, long h

SYNC struct Result sync_leaf(ARGS);
SYNC struct Result sync_relay(ARGS);
ASYNC struct Result plain(ARGS, const long *x, const long *y);
ASYNC struct Result contextual(ARGS, const long *x CTX, const long *y AX);
ASYNC struct Result grow(ARGS, const long *x CTX, const long *y AX);
ASYNC struct Result shrink(ARGS, const long *x, const long *y);

#ifdef CALLER
SYNC struct Result sync_leaf(ARGS)
{
    struct Result r = {{a, b+c, d+e, f+g, h}};
    return r;
}
ASYNC struct Result plain(ARGS, const long *x, const long *y)
{
    struct Result r = {{a+*x, b+c, d+e, f+g, h+*y}};
    return r;
}
ASYNC struct Result contextual(ARGS, const long *x CTX, const long *y AX)
{
    struct Result r = {{a+*x, b+c, d+e, f+g, h+*y}};
    return r;
}
int main(void)
{
    const long x = 101, y = 103;
    struct Result s = sync_relay(1,2,3,4,5,6,7,8);
    struct Result a = grow(1,2,3,4,5,6,7,8,&x,&y);
    struct Result b = shrink(1,2,3,4,5,6,7,8,&x,&y);
    for (int i = 0; i < 5; i++)
    {
        const long sync_expected[] = {8,13,9,5,1};
        const long async_expected[] = {109,13,9,5,104};
        if (s.values[i] != sync_expected[i] || a.values[i] != async_expected[i] || b.values[i] != async_expected[i])
            return 1;
    }
    return 0;
}
#else
SYNC struct Result sync_relay(ARGS) { TAIL sync_leaf(h,g,f,e,d,c,b,a); }
ASYNC struct Result grow(ARGS, const long *x CTX, const long *y AX)
{
    __typeof__(plain) *volatile callee = plain;
    TAIL callee(h,g,f,e,d,c,b,a,x,y);
}
ASYNC struct Result shrink(ARGS, const long *x, const long *y) { TAIL contextual(h,g,f,e,d,c,b,a,x,y); }
#endif
