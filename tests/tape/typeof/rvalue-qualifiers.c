// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __typeof__ of a value that is no object drops its operand's qualifiers, as clang's rvalue's type (#4683): unary +
// and - of floating, long double and 128-bit objects, a comma's right operand, postfix ++ and --, a cast to a
// qualified type, a statement expression. Objects keep theirs: a name, a member, an element, a dereference. The path
// kept the qualifiers, so _Generic chose another association, and a declaration of such a type left as a const object
// without an initializer. Each Q is 1 where the type is qualified; run's result is clang 23.1's at -O0 and -O2.
#define Q(n, e, T)                                                                                                     \
    static __typeof__(e) t##n;                                                                                          \
    r = r * 2 + _Generic(&t##n, T*: 0, volatile T*: 1, const T*: 1, const volatile T*: 1, default: 7)

typedef struct
{
    volatile float f;
    volatile int i;
} S;

volatile float vf;
volatile double vd;
volatile long double vl;
volatile __int128 vw;
volatile int vi;
volatile long vlong;
volatile _Bool vb;
const int ci = 1;
const double cd = 2.0;
int* volatile vp;
volatile int va[3];

long run(long x)
{
    S s = { 1.0f, 2 };
    S* ps = &s;
    long r = 0;
    Q(1, +vf, float);
    Q(2, -vd, double);
    Q(3, -vl, long double);
    Q(4, +vw, __int128);
    Q(5, -cd, double);
    Q(6, +s.f, float);
    Q(7, -ps->f, float);
    Q(8, (0, vi), int);
    Q(9, (0, ci), int);
    Q(10, (0, vf), float);
    Q(11, (0, va[1]), int);
    Q(12, vi++, int);
    Q(13, vlong--, long);
    Q(14, vf++, float);
    Q(15, vb++, _Bool);
    Q(16, s.i--, int);
    Q(17, va[2]++, int);
    Q(18, (volatile int)vi, int);
    Q(19, (const long)x, long);
    Q(20, ({ vi; }), int);
    Q(21, vi, int);
    Q(22, ci, int);
    Q(23, s.f, float);
    Q(24, ps->i, int);
    Q(25, va[0], int);
    Q(26, *&vi, int);
    __typeof__((0, ci)) assigned;
    assigned = (int)x;
    __typeof__(+vf) plain = 1.5f;
    plain += 1.0f;
    return r * 1000 + assigned * 10 + (long)plain;
}
