// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SWIFT __attribute__((swiftcall,noinline))
#define ASYNC __attribute__((swiftasynccall,noinline))
#define CONTEXT __attribute__((swift_context))

struct Words { long x[6]; };
struct Floats { float x[5]; };

SWIFT struct Words update(struct Words, long *, struct Words, struct Floats);
SWIFT struct Words forward(struct Words, long *, struct Words, struct Floats);
ASYNC struct Floats spill(long, long, long, long, long, long, struct Floats, struct Words, long, long * CONTEXT);

#ifdef CALLER
int main(void)
{
    struct Words a = {{2, 3, 5, 7, 11, 13}};
    struct Floats f = {{1.5f, 2.5f, 4, 9, 3}};
    __typeof__(forward) *volatile probe = forward;
    struct Words r = probe(a, &a.x[3], a, f);
    if (r.x[0] != 179 || r.x[5] != 13 || a.x[3] != 7 || a.x[4] != 11 || f.x[2] != 4)
    {
        return 1;
    }
    struct Floats v = spill(1,2,3,4,5,6,f,a,8,&r.x[5]);
    return v.x[0] != 166 || v.x[1] != 2.5f || v.x[4] != 3;
}
#else
SWIFT struct Words update(struct Words a, long *p, struct Words b, struct Floats f)
{
    a.x[3] = 90;
    b.x[4] = 12;
    f.x[2] = 30;
    a.x[0] = a.x[3] + *p + b.x[4] + f.x[2] + a.x[5] + b.x[3] + (long)(f.x[0] + f.x[1]) + b.x[0] + b.x[1] + b.x[4] - 1;
    return a;
}
SWIFT struct Words forward(struct Words a, long *p, struct Words b, struct Floats f)
{
    return update(a, p, b, f);
}
ASYNC struct Floats spill(long a, long b, long c, long d, long e, long g, struct Floats f, struct Words h, long i, long *context CONTEXT)
{
    f.x[0] = a + b + c + d + e + g + 4*(long)f.x[3] + 8*h.x[4] + i + *context;
    return f;
}
#endif
