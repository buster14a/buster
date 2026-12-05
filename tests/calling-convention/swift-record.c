// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SWIFT __attribute__((swiftcall,noinline))
#define ASYNC __attribute__((swiftasynccall,noinline))
#define CONTEXT __attribute__((swift_context))

struct Words { int a[3]; };
struct Mixed { double x; short y; };
struct Reversed { int x; double y; };
struct Reals { double a[2]; };
struct One { int x; };
struct Real { float x; };
struct Longs { long a, b; };

SWIFT struct Mixed mixed(struct Words w, struct Reversed r, long *context CONTEXT);
ASYNC struct Reals pair(struct Reals x, struct Mixed m);
SWIFT struct Real spill(long, long, long, long, long, long, struct One, double, double, double, double, double, double, double, double, struct Real);

ASYNC long split(long, long, long, long, long, struct Longs, long, struct Reversed, struct Longs);
SWIFT double split_fp(double, double, double, double, double, double, double, struct Reals, struct Mixed, struct Reals, long);

struct Floats { float a[2]; };
struct FloatInt { float x; int y; };
struct IntFloat { int x; float y; };
SWIFT struct FloatInt halves(struct Floats, struct IntFloat);
ASYNC struct Floats spill_halves(double, double, double, double, double, double, double, struct Floats, struct Floats, struct FloatInt);

#ifdef CALLER
int main(void)
{
    long bias = 11;
    __typeof__(mixed) *volatile probe = mixed;
    struct Mixed m = probe((struct Words){{1, 3, 5}}, (struct Reversed){7, 9.5}, &bias);
    if (m.x != 17.5 || m.y != 19)
    {
        return 1;
    }
    struct Reals p = pair((struct Reals){{4, 8.5}}, m);
    if (p.a[0] != 25.5 || p.a[1] != 29)
    {
        return 2;
    }
    struct Real r = spill(2, 0, 0, 0, 0, 3, (struct One){13}, 1, 0, 0, 0, 0, 0, 0, 4, (struct Real){6.5f});
    if (r.x != 29.5f)
    {
        return 3;
    }
    if (split(1, 2, 3, 4, 5, (struct Longs){6, 7}, 8, (struct Reversed){9, 10.5}, (struct Longs){11, 12}) != 193)
    {
        return 4;
    }
    if (split_fp(1, 2, 3, 4, 5, 6, 7, (struct Reals){{8, 9.5}}, (struct Mixed){10.5, 11}, (struct Reals){{12, 13}}, 14) != 196.5)
    {
        return 5;
    }
    __typeof__(halves) *volatile small = halves;
    struct FloatInt h = small((struct Floats){{3.5f, 4.5f}}, (struct IntFloat){7, 9.5f});
    if (h.x != 17.5f || h.y != 34)
    {
        return 6;
    }
    struct Floats z = spill_halves(1, 2, 3, 4, 5, 6, 7, (struct Floats){{8, 9.5f}}, (struct Floats){{10.5f, 11}},
                                   (struct FloatInt){12.5f, 13});
    return z.a[0] != 59.0f || z.a[1] != 55.5f;
}
#else
SWIFT struct Mixed mixed(struct Words w, struct Reversed r, long *context CONTEXT)
{
    return (struct Mixed){r.y + w.a[0] + r.x, w.a[1] + w.a[2] + *context};
}
ASYNC struct Reals pair(struct Reals x, struct Mixed m)
{
    return (struct Reals){{m.x + 2 * x.a[0], m.y + x.a[1] + 1.5}};
}
SWIFT struct Real spill(long a, long, long, long, long, long f, struct One i, double u, double, double, double, double, double, double, double v, struct Real r)
{
    return (struct Real){r.x + i.x + a + f + u + v};
}
ASYNC long split(long a, long b, long c, long d, long e, struct Longs f, long g, struct Reversed h, struct Longs i)
{
    return a + b + c + d + e + f.a + 2*f.b + 3*g + 4*h.x + (long)(5*h.y) + 2*i.a + 2*i.b;
}
SWIFT double split_fp(double a, double b, double c, double d, double e, double f, double g, struct Reals h, struct Mixed i, struct Reals j, long k)
{
    return a + b + c + d + e + f + g + h.a[0] + 2*h.a[1] + 3*i.x + 4*i.y + j.a[0] + 2*j.a[1] + 2*k;
}
SWIFT struct FloatInt halves(struct Floats p, struct IntFloat q)
{
    return (struct FloatInt){p.a[0] + p.a[1] + q.y, 3*q.x + (int)(p.a[0] + q.y)};
}
ASYNC struct Floats spill_halves(double a, double b, double c, double d, double e, double f, double g, struct Floats h, struct Floats i, struct FloatInt j)
{
    return (struct Floats){{a + b + c + d + e + f + g + h.a[0] + i.a[0] + j.x, 2*h.a[1] + i.a[1] + j.x + j.y}};
}
#endif
