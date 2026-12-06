// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))
struct __attribute__((packed)) Five { char a; int b; };
struct __attribute__((packed)) Nine { char a; double d; };
struct __attribute__((packed)) Thirteen { char a; int b; long c; };

struct __attribute__((packed)) TwentyOne { char a; double d; long l; float f; };
SYNC struct TwentyOne twenty_one(struct TwentyOne, struct TwentyOne);
SYNC struct Nine nine(long, long, long, long, long, struct Nine, long);
ASYNC struct Thirteen thirteen(struct Thirteen, struct Five, struct Nine);

#ifdef CALLER
int main(void)
{
    struct Five f = {3, 0x1020304};
    struct Nine n = {7, 53.0};
    struct Thirteen t = {11, 31, 0x1122334400000000L};
    struct Nine b = nine(1, 2, 3, 4, 5, n, 19);
    struct Thirteen c = thirteen(t, f, n);
    struct TwentyOne x = twenty_one((struct TwentyOne){7,3.5,31,2.25f}, (struct TwentyOne){11,4.25,41,5.5f});
    return x.a != 18 || x.d != 7.75 || x.l != 72 || x.f != 7.75f || b.a != 26 || b.d != 68.0 || c.a != 21 || c.b != 31 + f.b || c.c != t.c + 53;
}
#else
SYNC struct TwentyOne twenty_one(struct TwentyOne u, struct TwentyOne v)
{
    return (struct TwentyOne){u.a + v.a, u.d + v.d, u.l + v.l, u.f + v.f};
}

SYNC struct Nine nine(long a, long b, long c, long d, long e, struct Nine v, long z)
{
    v.d += a + b + c + d + e;
    v.a += z;
    return v;
}

ASYNC struct Thirteen thirteen(struct Thirteen t, struct Five f, struct Nine n)
{
    t.a += f.a + n.a;
    t.b += f.b;
    t.c += (long)n.d;
    return t;
}
#endif
