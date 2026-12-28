// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `c ? a : b` with an __int128 arm and another arithmetic arm has the arms' common type on both paths (C17 6.5.15p5,
// #6181): the floating one with float, double or long double, unsigned __int128 when either arm is that. Each function
// uses the result where a wrong type or a missing conversion shows. ternary_wide_main.c prints the values.
typedef __int128 S;
typedef unsigned __int128 U;

struct Fields
{
    int narrow : 5;
    unsigned full : 32;
    unsigned long wide : 40;
};

double wide_sink(int tag, double value, int last);

// Both orders of a pair of arms: the value, a conversion, an operand of a wider expression and an argument.
#define PAIR(NAME, A, B) \
    double NAME##_value(int c, A a, B b) { return (double)(c ? a : b); } \
    float NAME##_float(int c, A a, B b) { return (float)(c ? a : b); } \
    double NAME##_operand(int c, A a, B b, double x) { return x - (c ? a : b) * 2 + (c ? b : a); } \
    double NAME##_argument(int c, A a, B b) \
    { \
        const double first = wide_sink(1, c ? a : b, 7); \
        const double second = wide_sink(2, !c ? a : b, 9); \
        return first + second; \
    } \
    int NAME##_test(int c, A a, B b) { return ((c ? a : b) < 0) + 2 * ((c ? a : b) > 1) + 4 * !(c ? a : b); } \
    int NAME##_type(int c, A a, B b) \
    { \
        return _Generic(c ? a : b, float: 1, double: 2, long double: 3, S: 4, U: 5, default: 6) + 10 * (int)sizeof(c ? a : b); \
    } \
    double NAME##_memory(int c, const A* a, const B* b, double* out) \
    { \
        out[c] = c ? a[1] : b[1]; \
        return *out += c ? a[c] : b[c]; \
    }

#define PAIRS(NAME, A, B) PAIR(NAME, A, B) PAIR(NAME##_r, B, A)

PAIRS(s_float, S, float)
PAIRS(s_double, S, double)
PAIRS(s_ldouble, S, long double)
PAIRS(u_float, U, float)
PAIRS(u_double, U, double)
PAIRS(u_ldouble, U, long double)
PAIRS(s_u, S, U)
PAIRS(s_int, S, int)
PAIRS(u_int, U, int)
PAIRS(s_ulong, S, unsigned long)
PAIRS(u_ulong, U, unsigned long)
PAIRS(s_bool, S, _Bool)
PAIRS(u_schar, U, signed char)

// The sign of a 128-bit result: a shift, a division, a remainder and a comparison.
#define SIGN(NAME, A, B) \
    unsigned long NAME##_shift(int c, A a, B b) { return (unsigned long)((c ? a : b) >> 100); } \
    unsigned long NAME##_divide(int c, A a, B b) { return (unsigned long)(((c ? a : b) / 3) >> 64); } \
    unsigned long NAME##_rest(int c, A a, B b) { return (unsigned long)((c ? a : b) % 1000003); } \
    int NAME##_less(int c, A a, B b) { return (c ? a : b) < 5; }

SIGN(sign_su, S, U)
SIGN(sign_us, U, S)
SIGN(sign_ui, U, int)
SIGN(sign_iu, int, U)
SIGN(sign_ss, S, S)
SIGN(sign_sl, S, unsigned long)

unsigned long field_arms(int c, struct Fields* f, U u, S s)
{
    const unsigned long narrow = (unsigned long)((c ? f->narrow : u) >> 90);
    const unsigned long full = (unsigned long)((c ? s : f->full) >> 3);
    const unsigned long wide = (unsigned long)((c ? f->wide : u) >> 5);
    return narrow * 31 + full * 7 + wide;
}

// GNU `a ?: b`, whose first operand is also the true arm.
double elvis_double(double d, S s) { return d ?: s; }
double elvis_float(float f, U u) { return (f ?: u) + 1; }
unsigned long elvis_int(int i, U u) { return (unsigned long)((i ?: u) >> 70); }

// Constant arms, and arms that are themselves conditionals.
double constants(int c, S s, U u) { return (c ? s : 0.5) + (c ? 0.25f : u) + (c ? 3 : u) + (c ? -1 : s); }
double nested(int c, int e, S s, U u, double d, float f) { return (c ? e ? s : f : e ? u : d) - (c ? (e ? d : s) : (e ? s : u)); }

// Values wait in registers while the conditional converts an arm, which calls a libgcc function.
double waiting(int c, long a, long b, double d, S s, U u)
{
    return (a + 1) * ((b ^ 3) + ((a - b) * ((a | 5) + ((b & 9) - ((a ^ b) + ((c ? s : d) + (c ? d : u) * (c ? s : u)))))));
}
long waiting_whole(int c, long a, long b, double d, S s)
{
    return (a + 1) ^ ((b ^ 3) + ((a - b) * ((a | 5) + ((b & 9) - ((a ^ b) + (long)(c ? s : d))))));
}
double loop(int n, S s, double d)
{
    double sum = 0;
    for (int i = 0; i < n; i += 1)
    {
        sum += i & 1 ? s * i : d;
        sum -= i & 2 ? d : s + i;
    }
    return sum;
}

// GNU C's `?:` with one arm of type void has none, whatever the other arm is (#6499). The arm that is chosen is evaluated, and only that.
static int steps;
static long double step_ld(long double x) { steps += 1; return x * 2; }
static S step_s(S x) { steps += 100; return x; }
static void step(void) { steps += 10; }
int void_arms(int c, long double x, S w, long double* y)
{
    steps = 0;
    c ? step() : step_ld(x);
    c ? step_ld(x) : step();
    c ? step() : (void)(*y = step_ld(x));
    c ? (*y = x + 1) : step();
    c ? step_s(w) : step();
    c ? step() : (w = step_s(7));
    (void)(c ? step_ld(1) : step());
    for (int i = 0; i < 3; c ? step() : step_ld(i), i += 1)
    {
    }
    return steps * 10 + (int)w;
}
