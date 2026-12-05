// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))
typedef int Vec __attribute__((vector_size(16)));
struct Mix { Vec v; long n; };
struct Reverse { double a; Vec v; };
struct Trio { Vec v[3]; };
struct Quad { __float128 v; double x; };
struct Both { Vec v; long n; double d; };
struct Halves { Vec a; double b; Vec c; _Float16 d; };
SYNC struct Halves halves(struct Halves, struct Halves);

SYNC struct Mix mix(long, long, long, long, long, long, long, struct Mix, struct Mix);
ASYNC struct Reverse reverse(double, double, double, double, double, double, double, struct Reverse, long, struct Reverse);
SYNC struct Trio trio(double, double, double, double, double, double, double, struct Trio, struct Trio);
ASYNC struct Quad quad(struct Quad, struct Quad);
SYNC struct Both both(double, double, double, double, double, double, double, double, double, struct Both, long, struct Both);

#ifdef CALLER
int main(void)
{
    struct Mix a = { {1, 2, 3, 4}, 17 }, b = { {5, 7, 9, 11}, 23 };
    struct Mix m = mix(1, 2, 3, 4, 5, 6, 7, a, b);
    if (m.v[0] != 6 || m.v[3] != 15 || m.n != 68)
    {
        return 1;
    }
    struct Reverse u = {1.5, {2, 3, 5, 7}}, w = {2.25, {11, 13, 17, 19}};
    struct Reverse r = reverse(1, 2, 3, 4, 5, 6, 7, u, 11, w);
    if (r.a != 31.75 || r.v[0] != 13 || r.v[3] != 37)
    {
        return 2;
    }
    struct Trio c = { .v = {{1, 2, 3, 4}, {5, 6, 7, 8}, {9, 10, 11, 12}} };
    struct Trio d = { .v = {{13, 14, 15, 16}, {17, 18, 19, 20}, {21, 22, 23, 24}} };
    struct Trio t = trio(1, 2, 3, 4, 5, 6, 7, c, d);
    if (t.v[0][0] != 22 || t.v[0][3] != 28 || t.v[1][2] != 26 || t.v[2][3] != 56)
    {
        return 3;
    }
    struct Quad q = {1.375Q, 3.5}, s = {2.125Q, 7.25};
    struct Quad qr = quad(q, s);
    struct Both j = {{1, 3, 5, 7}, 17, 2.25}, k = {{11, 13, 17, 19}, 23, 3.75};
    struct Both br = both(1, 2, 3, 4, 5, 6, 7, 8, 9, j, 13, k);
    struct Halves h = { {1, 3, 5, 7}, 11.25, {13, 17, 19, 23}, 1.25f16 };
    struct Halves z = halves(h, h);
    if (z.a[3] != 30 || z.b != 22.5 || z.c[0] != 14 || (float)z.d != 2.5f || h.a[3] != 7)
    {
        return 4;
    }
    return qr.v != s.v || qr.x != 10.75 || br.v[0] != 12 || br.v[3] != 26 || br.n != 53 || br.d != 51;
}
#else
SYNC struct Halves halves(struct Halves x, struct Halves y)
{
    x.a += y.c;
    x.b += y.b;
    x.c += y.a;
    x.d += y.d;
    return x;
}

SYNC struct Mix mix(long a, long b, long c, long d, long e, long f, long g, struct Mix x, struct Mix y)
{
    x.v += y.v;
    x.n += y.n + a + b + c + d + e + f + g;
    return x;
}

ASYNC struct Reverse reverse(double a, double b, double c, double d, double e, double f, double g, struct Reverse x, long n, struct Reverse y)
{
    x.a += y.a + a + b + c + d + e + f + g;
    x.v += y.v;
    x.v[3] += (int)n;
    return x;
}

SYNC struct Trio trio(double a, double b, double c, double d, double e, double f, double g, struct Trio x, struct Trio y)
{
    x.v[0] += y.v[2];
    x.v[1] += y.v[1];
    x.v[2] += y.v[0];
    x.v[2][3] += (int)(a + b + c + d + e + f + g);
    return x;
}

ASYNC struct Quad quad(struct Quad x, struct Quad y)
{
    x.v = y.v;
    x.x += y.x;
    return x;
}

SYNC struct Both both(double a, double b, double c, double d, double e, double f, double g, double h, double i,
                      struct Both x, long n, struct Both y)
{
    x.v += y.v;
    x.n += y.n + n;
    x.d += y.d + a + b + c + d + e + f + g + h + i;
    return x;
}
#endif
