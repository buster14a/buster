// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))
struct Pair { signed char first; _Alignas(64) signed char last; };
struct Mixed { double start; _Alignas(32) float next; int last; };
struct Far { long a; _Alignas(4096) double b; unsigned flags:8; int tail; };
struct Large { float a, b, c; _Alignas(64) float d; float e; };

SYNC struct Pair pair(long, long, long, long, long, struct Pair, struct Pair);
ASYNC struct Mixed mixed(double, double, double, double, double, double, double, long, long, long, long, long, struct Mixed, struct Mixed, long);
SYNC struct Far far(struct Far, struct Far);
ASYNC struct Large large(struct Large, struct Large);

#ifdef CALLER
int main(void)
{
    struct Pair p = {3, 7}, q = {11, 19};
    struct Pair r = pair(1, 2, 3, 4, 5, p, q);
    if (r.first != 29 || r.last != 26)
    {
        return 1;
    }
    struct Mixed x = {1.5, 2.25f, 13}, y = {3.5, 4.25f, 17};
    struct Mixed m = mixed(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, x, y, 13);
    if (m.start != 33 || m.next != 56.5f || m.last != 43)
    {
        return 2;
    }
    struct Far u = {3, 2.75, 7, 5}, v = {13, 4.25, 11, 9};
    struct Far w = far(u, v);
    if (w.a != 16 || w.b != 7.0 || w.flags != 18 || w.tail != 14)
    {
        return 3;
    }
    struct Large a = {1, 2, 3, 4, 5}, b = {6, 7, 8, 9, 10};
    struct Large c = large(a, b);
    return c.a != 7 || c.e != 15 || a.e != 5;
}
#else
SYNC struct Pair pair(long a, long b, long c, long d, long e, struct Pair x, struct Pair y)
{
    x.first += a + b + c + d + e + y.first;
    x.last += y.last;
    return x;
}

ASYNC struct Mixed mixed(double a, double b, double c, double d, double e, double f, double g,
                         long h, long i, long j, long k, long l, struct Mixed x, struct Mixed y, long z)
{
    x.start += a + b + c + d + e + f + g + y.start;
    x.next += h + i + j + k + l + y.next;
    x.last += z + y.last;
    return x;
}

SYNC struct Far far(struct Far x, struct Far y)
{
    x.a += y.a;
    x.b += y.b;
    x.flags += y.flags;
    x.tail += y.tail;
    return x;
}

ASYNC struct Large large(struct Large x, struct Large y)
{
    x.a += y.a;
    x.e += y.e;
    return x;
}
#endif
