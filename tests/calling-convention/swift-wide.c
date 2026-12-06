// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef int Vec __attribute__((vector_size(16)));
struct Wrap { union { Vec v; } a[1]; };
#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))
SYNC struct Wrap vector_sum(struct Wrap, long, struct Wrap);
ASYNC struct Wrap vector_stack(double, double, double, double, double, double, double, double, double, struct Wrap, long, struct Wrap);
struct __attribute__((packed)) Packed8 { char first; int value; char tail[3]; };
struct __attribute__((packed)) Packed16 { char first; double value; char tail[7]; };
ASYNC struct Packed16 packed(long, long, long, long, long, struct Packed16, struct Packed8);
struct __attribute__((packed)) Mixed { float first; double unaligned; int last; };
SYNC struct Mixed mixed(double, double, double, double, double, double, double, long, long, long, long, long, struct Mixed, struct Mixed);
struct __attribute__((packed)) BigPacked { unsigned int flags:8; long data[5]; };
SYNC struct BigPacked packed_copy(struct BigPacked, const long *);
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
    struct Packed8 small = { 7, 0x112233, {3, 5, 9} };
    struct Packed16 packed_input = { 11, 3.25, {1, 2, 3, 4, 5, 6, 7} };
    struct Packed16 pr = packed(1, 2, 3, 4, 5, packed_input, small);
    if (pr.first != 18 || pr.value != 3.25 + 0x112233 + 15 || pr.tail[6] != 16 || packed_input.tail[6] != 7)
    {
        return 3;
    }
    struct Mixed x = { 1.5f, 3.25, 19 };
    struct Mixed y = { 7.5f, 4.25, 29 };
    struct Mixed both = mixed(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, x, y);
    if (both.first != 16.0f || both.unaligned != 28.5 || both.last != 98)
    {
        return 5;
    }
    struct BigPacked original = { 3, {2, 5, 7, 11, 13} };
    const long delta = 17;
    struct BigPacked copied = packed_copy(original, &delta);
    if (copied.flags != 16 || copied.data[0] != 19 || copied.data[4] != 13 || original.data[0] != 2)
    {
        return 4;
    }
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
SYNC struct Mixed mixed(double a, double b, double c, double d, double e, double f, double g,
                        long h, long i, long j, long k, long l, struct Mixed x, struct Mixed y)
{
    x.first += y.first + g;
    x.unaligned += y.unaligned + a + b + c + d + e + f;
    x.last += y.last + h + i + j + k + l;
    return x;
}

SYNC struct BigPacked packed_copy(struct BigPacked v, const long *delta)
{
    v.flags += (unsigned)v.data[4];
    v.data[0] += *delta;
    return v;
}

ASYNC struct Packed16 packed(long a, long b, long c, long d, long e, struct Packed16 x, struct Packed8 y)
{
    x.first += y.first;
    x.value += y.value + a + b + c + d + e;
    x.tail[6] += y.tail[2];
    return x;
}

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
