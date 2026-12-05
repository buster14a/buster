// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SWIFT __attribute__((swiftcall,noinline))
#define ASYNC __attribute__((swiftasynccall,noinline))

struct Floats { float x, y, z; };
struct Doubles { double x[4]; };
struct Words { long x[4]; };

typedef float FloatPair __attribute__((vector_size(8)));
struct Pair { float _Complex z; FloatPair v; };
struct Padded { _Alignas(64) int x; };
SWIFT struct Pair channels(struct Pair);
ASYNC struct Padded padded(struct Padded, long);

struct Nested { struct { double x[3]; long y; } group[2]; };
union Overlay { struct Nested nested; long words[8]; };

struct Mixed { struct { float x; int y; } first; union { float f; unsigned i; } word; double last; };

ASYNC union Overlay nested(union Overlay, struct Nested);
SWIFT struct Mixed mixed(double, double, double, double, double, double, double,
                         long, long, long, long, long, struct Mixed, struct Mixed);
SWIFT struct Floats floats(struct Floats);
SWIFT struct Doubles doubles(struct Doubles);
ASYNC struct Words words(struct Words);
ASYNC long split(double, double, double, double, double, double, struct Floats, struct Doubles,
                 long, long, long, long, long, struct Words, long);

#ifdef CALLER
static __attribute__((noinline)) struct Doubles from_swift(struct Doubles d)
{
    return doubles(d);
}

int main(void)
{
    struct Pair source = { 2.0f + 3.0fi, {5.0f, 7.0f} };
    struct Pair pair = channels(source);
    struct Padded pad = {41};
    struct Padded ret = padded(pad, 5);
    if (__real__ pair.z != 7 || __imag__ pair.z != 10 || pair.v[0] != 15 || pair.v[1] != 14 || ret.x != 46)
        return 4;
    union Overlay overlay = { .nested = { .group = {{{1,2,3},4}, {{5,6,7},8}} } };
    union Overlay changed = nested(overlay, overlay.nested);
    if (changed.nested.group[0].y != 12 || changed.nested.group[1].x[2] != 10 ||
        overlay.nested.group[0].y != 4 || overlay.nested.group[1].x[2] != 7)
        return 3;
    struct Floats f = {1, 2, 4};
    struct Doubles d = {{3, 6, 9, 12}};
    struct Words w = {{5, 7, 11, 0x1234567800000000L}};
    __typeof__(words)* volatile indirect = words;
    struct Floats a = floats(f);
    struct Doubles b = from_swift(d);
    struct Words c = indirect(w);
    if (a.x != 4 || a.y != 3 || a.z != 8 || b.x[0] != 3 || b.x[1] != 9 || b.x[2] != 9 ||
        b.x[3] != 24 || c.x[0] != 17 || c.x[1] != 7 || c.x[2] != 11 || c.x[3] != w.x[3] + 1)
    {
        return 1;
    }
    struct Mixed m = {{1.5f, 4}, {.i = 7}, 12.25};
    struct Mixed n = mixed(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, m, m);
    if (n.first.x != 29.5f || n.first.y != 54 || n.word.i != 15 || n.last != 27.5)
    {
        return 2;
    }
    return split(1, 2, 3, 4, 5, 6, f, d, 12, 16, 20, 24, 28, w, 30) != w.x[3] + 211;
}
#else
SWIFT struct Pair channels(struct Pair p)
{
    __real__ p.z += p.v[0];
    __imag__ p.z += p.v[1];
    p.v[0] *= 3;
    p.v[1] *= 2;
    return p;
}
ASYNC struct Padded padded(struct Padded p, long n) { p.x += n; return p; }

ASYNC union Overlay nested(union Overlay v, struct Nested w)
{
    v.nested.group[0].y += w.group[1].y;
    v.nested.group[1].x[2] += w.group[0].x[2];
    return v;
}

SWIFT struct Mixed mixed(double a, double b, double c, double d, double e, double f, double g,
                         long h, long i, long j, long k, long l, struct Mixed x, struct Mixed y)
{
    x.first.x += a + b + c + d + e + f + g;
    x.first.y += h + i + j + k + l;
    x.word.i += y.word.i + 1;
    x.last += y.last + 3;
    return x;
}

SWIFT struct Floats floats(struct Floats f)
{
    f.x += 3;
    f.y += 1;
    f.z *= 2;
    return f;
}

SWIFT struct Doubles doubles(struct Doubles d)
{
    d.x[1] += 3;
    d.x[3] *= 2;
    return d;
}

ASYNC struct Words words(struct Words w)
{
    w.x[0] += 12;
    w.x[3] += 1;
    return w;
}

ASYNC long split(double a, double b, double c, double d, double e, double g, struct Floats f, struct Doubles v,
                 long h, long i, long j, long k, long l, struct Words w, long n)
{
    return (long)(a + b + c + d + e + g + f.x + f.y + f.z + v.x[0] + v.x[1] + v.x[2] + v.x[3]) +
           h + i + j + k + l + w.x[0] + w.x[1] + w.x[2] + w.x[3] + n;
}
#endif
