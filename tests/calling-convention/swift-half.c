// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))
struct Half { union { _Float16 x; } a[1]; };
struct BHalf { __bf16 x; };
struct Pair { _Float16 x, y; };
struct Triple { _Float16 v[3]; };
struct Four { __bf16 a, b, c, d; };
struct Mixed { _Float16 a; short b; float c; _Float16 d; };
struct WithDouble { _Float16 a, b; double c; };
struct WithLong { long a; _Float16 b, c; };
struct Spaced { double a; _Float16 b; _Alignas(32) long c; };
struct Many { _Float16 v[5]; };
typedef int V __attribute__((vector_size(16)));
struct Vectors { V v[5]; };
struct Ints { __int128 v[3]; };
struct Quads { __float128 v[5]; };
struct Exts { long double v[5]; };

SYNC struct Half spilled(double, double, double, double, double, double, double, double, double, struct Half, long);
ASYNC struct BHalf second(struct BHalf, struct BHalf);
SYNC struct Pair pair(double, double, double, double, double, double, double, struct Pair, struct Pair);
ASYNC struct Triple triple(double, double, double, double, double, double, double, double, struct Triple, struct Triple);
SYNC struct Four four(double, double, double, double, double, double, double, long, long, long, long, long, struct Four, struct Four, long);
ASYNC struct Mixed mixed(struct Mixed, struct Mixed);
SYNC struct WithLong wider(struct WithDouble, struct WithLong);
ASYNC struct Spaced spaced(struct Spaced, struct Spaced);
SYNC struct Many half_copy(struct Many, struct Half);
ASYNC struct Vectors vectors(struct Vectors, int);
SYNC struct Ints ints(struct Ints, long);
ASYNC struct Quads quads(struct Quads, int);
SYNC struct Exts exts(struct Exts, long);

#ifdef CALLER
int main(void)
{
    struct Half h = { .a = {{ .x = 3.25f16 }} };
    struct Half r = spilled(1, 2, 3, 4, 5, 6, 7, 8, 9, h, 11);
    if ((float)r.a[0].x != 23.25f)
    {
        return 1;
    }
    struct BHalf b, c;
    unsigned short left = 0x3fc0, right = 0x4060, out;
    __builtin_memcpy(&b, &left, sizeof(left));
    __builtin_memcpy(&c, &right, sizeof(right));
    struct BHalf s = second(b, c);
    __builtin_memcpy(&out, &s, sizeof(out));
    if (out != right)
    {
        return 2;
    }
    struct Pair p = pair(1, 2, 3, 4, 5, 6, 7, (struct Pair){2, 3}, (struct Pair){5, 7});
    if (p.x != 10 || p.y != 7)
    {
        return 4;
    }
    struct Triple t = triple(1, 2, 3, 4, 5, 6, 7, 8, (struct Triple){{3, 5, 7}}, (struct Triple){{11, 13, 17}});
    if (t.v[0] != 24 || t.v[1] != 16 || t.v[2] != 21)
    {
        return 5;
    }
    struct Four f = {2, 3, 4, 5}, g = {6, 7, 8, 9};
    struct Four fr = four(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, f, g, 13);
    if ((float)fr.a != 5 || (float)fr.b != 8 || (float)fr.c != 3 || (float)fr.d != 6)
    {
        return 6;
    }
    struct Mixed mix = mixed((struct Mixed){2, 3, 5, 7}, (struct Mixed){11, 13, 17, 19});
    if (mix.a != 18 || mix.b != 16 || mix.c != 22 || mix.d != 21)
    {
        return 7;
    }

    struct WithLong wide = wider((struct WithDouble){3, 5, 2.25}, (struct WithLong){0x102030405060708L, 7, 11});
    if (wide.a != 0x102030405060709L || wide.b != 10 || wide.c != 16)
    {
        return 8;
    }

    struct Spaced apart = spaced((struct Spaced){3.25, 4, 9}, (struct Spaced){5.125, 6, 12});
    if (apart.a != 8.375 || apart.b != 10 || apart.c != 21)
    {
        return 9;
    }

    struct Many m = { {1, 2, 3, 4, 5} };
    struct Many mr = half_copy(m, h);
    if ((float)mr.v[0] != 4.25f || (float)mr.v[4] != 6.0f || (float)m.v[0] != 1.0f)
    {
        return 3;
    }
    struct Vectors v = { .v = { [4] = {3, 4, 5, 6} } };
    struct Vectors vr = vectors(v, 7);
    struct Ints i = { .v = { [2] = ((__int128)7 << 80) + 3 } };
    struct Ints ir = ints(i, 13);
    struct Quads q = { .v = { [0] = 3.125Q, [4] = 15.5Q } };
    struct Quads qr = quads(q, 1);
    struct Exts e = { .v = { [0] = 5.125L, [4] = 13.0L } };
    struct Exts er = exts(e, 7);
    return vr.v[4][3] != 13 || v.v[4][3] != 6 || ir.v[2] != i.v[2] + 13 || i.v[2] != ((__int128)7 << 80) + 3 ||
           qr.v[0] != 15.5Q || q.v[0] != 3.125Q || er.v[4] != 20.0L || e.v[4] != 13.0L;
}
#else
SYNC struct Half spilled(double a, double b, double c, double d, double e, double f, double g, double h, double i, struct Half x, long y)
{
    x.a[0].x += (_Float16)(i + y);
    return x;
}

ASYNC struct BHalf second(struct BHalf x, struct BHalf y)
{
    return y;
}

SYNC struct Pair pair(double a, double b, double c, double d, double e, double f, double g, struct Pair p, struct Pair q)
{
    return (struct Pair){p.y + q.y, p.x + q.x};
}

ASYNC struct Triple triple(double a, double b, double c, double d, double e, double f, double g, double h, struct Triple p, struct Triple q)
{
    return (struct Triple){{p.v[2] + q.v[2], p.v[0] + q.v[1], (_Float16)(h + q.v[1])}};
}

SYNC struct Four four(double a, double b, double c, double d, double e, double f, double g, long h, long i, long j, long k, long l,
                      struct Four p, struct Four q, long z)
{
    if (a + b + c + d + e + f + g + h + i + j + k + l + z != 91)
    {
        p.d = 0;
    }
    return (struct Four){p.d, q.c, p.b, q.a};
}

ASYNC struct Mixed mixed(struct Mixed p, struct Mixed q)
{
    return (struct Mixed){p.d + q.a, p.b + q.b, p.c + q.c, p.a + q.d};
}

SYNC struct WithLong wider(struct WithDouble x, struct WithLong y)
{
    y.a += x.c == 2.25;
    y.b += x.a;
    y.c += x.b;
    return y;
}

ASYNC struct Spaced spaced(struct Spaced x, struct Spaced y)
{
    return (struct Spaced){x.a + y.a, x.b + y.b, x.c + y.c};
}

SYNC struct Many half_copy(struct Many m, struct Half h)
{
    m.v[0] += h.a[0].x;
    m.v[4] += 1;
    return m;
}

ASYNC struct Vectors vectors(struct Vectors v, int x)
{
    v.v[4][3] += x;
    return v;
}

SYNC struct Ints ints(struct Ints v, long x)
{
    v.v[2] += x;
    return v;
}

ASYNC struct Quads quads(struct Quads q, int n)
{
    if (n)
    {
        q.v[0] = q.v[4];
    }
    return q;
}

SYNC struct Exts exts(struct Exts e, long v)
{
    e.v[4] += v;
    return e;
}
#endif
