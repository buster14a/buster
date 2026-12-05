// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SWIFT __attribute__((swiftcall,noinline))
#define ASYNC __attribute__((swiftasynccall,noinline))

struct Floats { float x, y, z; };
struct Doubles { double x[4]; };
struct Words { long x[4]; };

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
    return split(1, 2, 3, 4, 5, 6, f, d, 12, 16, 20, 24, 28, w, 30) != w.x[3] + 211;
}
#else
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
