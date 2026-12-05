// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef unsigned __int128 Word;
typedef long Vector __attribute__((vector_size(16)));
#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))

struct First { Word wide; long small; };
struct Last { long small; Word wide; };
struct Two { Word a, b; };
struct Both { Vector v; Word x; };
struct Floats { float a, b; Word x; };
struct Sparse { Word x; _Alignas(64) float v[2]; };
struct Chunks { long tag; Word wide; int a, b; };
struct Five { float a; int b; Word wide; int c; };

ASYNC struct Five five(struct Chunks, struct Five);
SYNC struct First first(long, long, long, long, long, struct First, long);
ASYNC struct Last last(long, long, long, long, struct Last, long);
SYNC struct Two pairs(long, long, long, struct Two, long);
SYNC struct Sparse sparse(long, long, long, long, long, struct Floats, struct Sparse, long);
ASYNC struct Both aligned(long, long, long, long, long, long, long, double, double, double, double, double, double, double, double, struct Both, struct Both);

#ifdef CALLER
int main(void)
{
    Word p = ((Word)0x123456789abL << 80) + 37;
    Word q = ((Word)0xabcdef01234L << 76) + 53;
    struct First f = first(1, 2, 3, 4, 5, (struct First){p, 17}, 19);
    if (f.wide != p + 19 || f.small != 32)
    {
        return 1;
    }
    struct Last l = last(1, 2, 3, 4, (struct Last){23, q}, 29);
    if (l.wide != q + 29 || l.small != 33)
    {
        return 2;
    }
    struct Two t = pairs(7, 11, 13, (struct Two){p, q}, 31);
    if (t.a != q + 31 || t.b != p + 31)
    {
        return 3;
    }
    struct Sparse s = sparse(1, 2, 3, 4, 5, (struct Floats){2.25f, 4.5f, p}, (struct Sparse){q, {3.0f, 7.25f}}, 23);
    if (s.x != p + q + 23 || s.v[0] != 20.25f || s.v[1] != 11.75f)
    {
        return 4;
    }
    struct Five separate = five((struct Chunks){7, p, 11, 13}, (struct Five){2.5f, 3, q, 5});
    if (separate.a != 9.5f || separate.b != 14 || separate.wide != p + q || separate.c != 18)
    {
        return 5;
    }
    struct Both x = {{37, 41}, p}, y = {{43, 47}, q};
    struct Both r = aligned(1, 2, 3, 4, 5, 6, 7, 1, 2, 3, 4, 5, 6, 7, 8, x, y);
    return r.x != p + q + 28 || r.v[0] != 80 || r.v[1] != 124;
}
#else
ASYNC struct Five five(struct Chunks x, struct Five y)
{
    return (struct Five){y.a + x.tag, y.b + x.a, y.wide + x.wide, y.c + x.b};
}

SYNC struct First first(long a, long b, long c, long d, long e, struct First f, long z)
{
    f.wide += z;
    f.small += a + b + c + d + e;
    return f;
}

ASYNC struct Last last(long a, long b, long c, long d, struct Last v, long z)
{
    v.wide += z;
    v.small += a + b + c + d;
    return v;
}

SYNC struct Two pairs(long a, long b, long c, struct Two t, long z)
{
    return (struct Two){t.b + z, t.a + (a + b + c)};
}

SYNC struct Sparse sparse(long a, long b, long c, long d, long e, struct Floats f, struct Sparse s, long z)
{
    s.x += f.x + z;
    s.v[0] += f.a + (a + b + c + d + e);
    s.v[1] += f.b;
    return s;
}

ASYNC struct Both aligned(long a, long b, long c, long d, long e, long f, long g, double h, double i, double j, double k,
                         double l, double m, double n, double o, struct Both x, struct Both y)
{
    x.x += y.x + (a + b + c + d + e + f + g);
    x.v += y.v;
    x.v[1] += (long)(h + i + j + k + l + m + n + o);
    return x;
}
#endif
