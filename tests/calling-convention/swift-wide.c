// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef int Vec __attribute__((vector_size(16)));
struct Wrap { union { Vec v; } a[1]; };
#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))
SYNC struct Wrap vector_sum(struct Wrap, long, struct Wrap);
ASYNC struct Wrap vector_stack(double, double, double, double, double, double, double, double, double, struct Wrap, long, struct Wrap);
struct Integer { unsigned __int128 h; };
struct Extended { long double v; };
struct Quad { __float128 v; };
SYNC struct Integer integer(long, long, long, long, long, struct Integer, long);
ASYNC struct Extended extended(long, struct Extended, long);
SYNC struct Quad quad(double, double, double, double, double, double, double, double, double, struct Quad);

#ifdef CALLER
int main(void)
{
    struct Wrap u = { .a = {{ .v = {3, 5, 7, 9} }} };
    struct Wrap v = { .a = {{ .v = {2, 4, 6, 8} }} };
    struct Wrap r = vector_sum(u, 2, v);
    struct Wrap s = vector_stack(1, 2, 3, 4, 5, 6, 7, 8, 9, u, 11, v);
    struct Integer h = { ((unsigned __int128)13 << 66) + 35 };
    struct Integer m = integer(1, 2, 3, 4, 5, h, 19);
    struct Extended e = { 1.125L };
    struct Extended out = extended(7, e, 11);
    struct Quad q = { 3.125Q };
    struct Quad qr = quad(1, 2, 3, 4, 5, 6, 7, 8, 9, q);
    if (m.h != h.h + 34 || out.v != 19.125L || qr.v != q.v)
    {
        return 2;
    }
    return r.a[0].v[0] != 9 || r.a[0].v[1] != 13 || r.a[0].v[2] != 17 || r.a[0].v[3] != 21 ||
           s.a[0].v[0] != 23 || s.a[0].v[1] != 11 || s.a[0].v[2] != 13 || s.a[0].v[3] != 17;
}
#else
SYNC struct Integer integer(long a, long b, long c, long d, long e, struct Integer h, long n)
{
    h.h += (unsigned long)(a + b + c + d + e + n);
    return h;
}
ASYNC struct Extended extended(long a, struct Extended x, long b)
{
    x.v += a + b;
    return x;
}
SYNC struct Quad quad(double a, double b, double c, double d, double e, double j, double k, double l, double m, struct Quad q)
{
    return q;
}

SYNC struct Wrap vector_sum(struct Wrap x, long n, struct Wrap y)
{
    x.a[0].v += y.a[0].v + (Vec){2, 2, 2, 2} * (int)n;
    return x;
}
ASYNC struct Wrap vector_stack(double a, double b, double c, double d, double e, double j, double k, double l, double m, struct Wrap x, long n, struct Wrap y)
{
    x.a[0].v[0] += (int)m + n;
    x.a[0].v[1] += y.a[0].v[2];
    x.a[0].v[2] += y.a[0].v[2];
    x.a[0].v[3] += y.a[0].v[3];
    return x;
}
#endif
