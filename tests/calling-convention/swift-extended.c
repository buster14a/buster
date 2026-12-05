// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef unsigned __int128 Word;
typedef long Vector __attribute__((vector_size(16)));
#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))

struct Mixed { float a, b; long double x; };
struct Two { long double x, y; double d; };
struct Three { long double v[3]; };
struct Four { long double v[4]; };
struct Ints { Word wide; long double x; double d; };
struct Vec { long double x; Vector v; long n; };

SYNC struct Mixed mixed(struct Mixed, struct Mixed);
ASYNC struct Two two(long, long, long, long, long, long, long, struct Two, struct Two);
SYNC struct Three triple(struct Four, struct Three);
SYNC struct Ints ints(long, long, long, long, long, struct Ints, long);
ASYNC struct Vec vec(double, double, double, double, double, double, double, double, double, struct Vec);

struct Center { float left; long double middle; float right; };
SYNC struct Center center(struct Center p, float delta);

#ifdef CALLER
int main(void)
{
    long double precise = 0x1.0000000000000002p0L;
    struct Center c = center((struct Center){3.5f, precise, 7.25f}, 2.0f);
    if (c.left != 9.25f || c.middle != precise || c.right != 1.5f)
    {
        return 6;
    }
    struct Mixed m = mixed((struct Mixed){1.25f, 3.5f, 11.0L}, (struct Mixed){5.125f, 7.25f, precise});
    if (m.a != 8.5f || m.b != 8.625f || m.x != precise)
    {
        return 1;
    }
    struct Two t = two(1, 2, 3, 4, 5, 6, 7, (struct Two){precise, 11.0L, 3.5}, (struct Two){17.0L, 23.0L, 7.25});
    if (t.x != 23.0L || t.y != precise || t.d != 38.75)
    {
        return 2;
    }
    struct Three r = triple((struct Four){{precise, 3, 5, 7}}, (struct Three){{11, 13, 17}});
    if (r.v[0] != 20.0L || r.v[1] != precise || r.v[2] != 17.0L)
    {
        return 3;
    }
    Word p = ((Word)0x123456789abL << 80) + 37;
    struct Ints i = ints(1, 2, 3, 4, 5, (struct Ints){p, precise, 17.25}, 19);
    if (i.wide != p + 19 || i.x != precise || i.d != 32.25)
    {
        return 4;
    }
    struct Vec v = vec(1, 2, 3, 4, 5, 6, 7, 8, 9, (struct Vec){precise, {13, 17}, 23});
    return v.x != precise || v.v[0] != 36 || v.v[1] != 26 || v.n != 68;
}
#else
SYNC struct Center center(struct Center p, float delta)
{
    return (struct Center){p.right + delta, p.middle, p.left - delta};
}

SYNC struct Mixed mixed(struct Mixed u, struct Mixed v)
{
    return (struct Mixed){u.a + v.b, u.b + v.a, v.x};
}

ASYNC struct Two two(long a, long b, long c, long d, long e, long f, long g, struct Two u, struct Two v)
{
    return (struct Two){v.y, u.x, u.d + v.d + (a + b + c + d + e + f + g)};
}

SYNC struct Three triple(struct Four u, struct Three v)
{
    return (struct Three){{u.v[3] + v.v[1], u.v[0], v.v[2]}};
}

SYNC struct Ints ints(long a, long b, long c, long d, long e, struct Ints v, long z)
{
    v.wide += z;
    v.d += a + b + c + d + e;
    return v;
}

ASYNC struct Vec vec(double a, double b, double c, double d, double e, double f, double g, double h, double i, struct Vec v)
{
    v.v[0] += v.n;
    v.v[1] += (long)i;
    v.n += (long)(a + b + c + d + e + f + g + h + i);
    return v;
}
#endif
