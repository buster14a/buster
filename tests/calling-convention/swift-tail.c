// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define ASYNC __attribute__((swiftasynccall, noinline))
#define SYNC __attribute__((swiftcall, noinline))
#define CONTEXT __attribute__((swift_context))
#define ASYNC_CONTEXT __attribute__((swift_async_context))
#define TAIL __attribute__((musttail)) return

ASYNC long leaf(long a, long b, long c, long d, long e, long f, long g, long h, const long *x CONTEXT, const long *y ASYNC_CONTEXT);
ASYNC long forward(long, long, long, long, long, long, long, long, const long * CONTEXT, const long * ASYNC_CONTEXT);
SYNC long sync_leaf(const long *x CONTEXT, long y);
SYNC long sync_forward(const long *x CONTEXT, long y);

ASYNC long plain(long, long, long, long, long, long, long, long, const long *, const long *);
ASYNC long grow(long, long, long, long, long, long, long, long, const long * CONTEXT, const long * ASYNC_CONTEXT);
ASYNC long shrink(long, long, long, long, long, long, long, long, const long *, const long *);

#ifdef CALLER
ASYNC long leaf(long a, long b, long c, long d, long e, long f, long g, long h, const long *x CONTEXT, const long *y ASYNC_CONTEXT)
{
    return a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g + 8*h + *x + 2 * *y;
}
ASYNC long plain(long a, long b, long c, long d, long e, long f, long g, long h, const long *x, const long *y)
{
    return a + 2*b + 3*c + 4*d + 5*e + 6*f + 7*g + 8*h + *x + 2 * *y;
}
SYNC long sync_leaf(const long *x CONTEXT, long y) { return *x + y; }

int main(void)
{
    const long x[] = {101, 103};
    const long y[] = {107, 109};
    return forward(1,2,3,4,5,6,7,8,x,y) != 8+14+18+20+20+18+14+8+103+218 ||
           sync_forward(x,5) != 107 ||
           grow(1,2,3,4,5,6,7,8,x,y) != 8+14+18+20+20+18+14+8+103+218 ||
           shrink(1,2,3,4,5,6,7,8,x,y) != 8+14+18+20+20+18+14+8+103+218;
}
#else
ASYNC long forward(long a, long b, long c, long d, long e, long f, long g, long h, const long *x CONTEXT, const long *y ASYNC_CONTEXT)
{
    __typeof__(leaf) *volatile callee = leaf;
    TAIL callee(h,g,f,e,d,c,b,a,x+1,y+1);
}
SYNC long sync_forward(const long *x CONTEXT, long y) { TAIL sync_leaf(x, y+1); }
ASYNC long grow(long a, long b, long c, long d, long e, long f, long g, long h, const long *x CONTEXT, const long *y ASYNC_CONTEXT)
{
    __typeof__(plain) *volatile callee = plain;
    TAIL callee(h,g,f,e,d,c,b,a,x+1,y+1);
}
ASYNC long shrink(long a, long b, long c, long d, long e, long f, long g, long h, const long *x, const long *y)
{
    TAIL leaf(h,g,f,e,d,c,b,a,x+1,y+1);
}
#endif
