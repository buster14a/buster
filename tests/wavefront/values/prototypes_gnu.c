// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU C: old-style definitions behind a prototype that passes char, short, _Bool or float as such. C17 6.7.6.3p15 has only
// prototypes with the promoted types (prototypes.c). clang and gcc take these too, and the prototype decides what a call
// converts and passes (#6202). For float in a static function gcc's calls and definitions disagree. prototypes_gnu_values() writes the
// values; prototypes_gnu_main.c prints them. opt_exec/old_style.c has some of them between two files.

#define PUT(e) (out[n] = (long)(e), n += 1)

// Ten parameters, more than there are registers.
long ten(char, short, unsigned char, long, double, void*, long, long, short, signed char);
long ten(a, b, c, d, e, p, f, g, h, i)
    char a;
    short b;
    unsigned char c;
    long d;
    double e;
    void* p;
    long f, g;
    short h;
    signed char i;
{
    return a + b * 2 + c * 3 + d * 5 + (long)(e * 7) + (p == 0) * 11 + f * 13 + g * 17 + h * 19 + i * 23;
}
static long call_ten(int m)
{
    return ten(m + 300, m + 70000, m, m, m, 0, m, m, m + 70000, m + 300);
}

// The last three come on the stack.
float eleven(float, float, float, float, float, float, float, float, float, double, float);
float eleven(a, b, c, d, e, f, g, h, i, j, k)
    float a, b, c, d, e, f, g, h, i, k;
    double j;
{
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + (float)j * 10 + k * 11;
}
static float call_eleven(int m)
{
    return eleven(m, m, m, m, m, m, m, m, m, m, m);
}

#define N __attribute__((noinline))
#define A __attribute__((always_inline)) inline
#define OLD_STYLE(f, S) \
    S int f##_char(char); \
    S int f##_char(x) char x; { return x + 1; } \
    S int f##_int(int); \
    S int f##_int(x) char x; { return x + 1; } \
    S int f##_none(x) char x; { return x + 1; } \
    S long f##_three(short, _Bool, unsigned char); \
    S long f##_three(x, b, y) short x; _Bool b; unsigned char y; { return x * 3 + b + y; } \
    S float f##_both(float, double); \
    S float f##_both(x, y) float x; double y; { return x + (float)y; } \
    S double f##_float(float); \
    S double f##_float(x) float x; { return x; } \
    S float f##_floats(x, c) float x; char c; { return x * c; } \
    static long f##_call(int m) \
    { \
        return f##_char(m) * 3L + f##_int(m) * 5L + f##_none(m) * 7L + f##_three(m, m, m) * 11L + (long)f##_both(m, m) * 13L + \
               ((long)f##_float(16777217 + m) - 16777216) * 17L + (long)f##_floats((double)m, 3) * 19L; \
    }
OLD_STYLE(plain, )
OLD_STYLE(internal, static)
OLD_STYLE(apart, static N)
OLD_STYLE(always, static A)
OLD_STYLE(maybe, static inline)

int truth(_Bool);
int truth(x)
    _Bool x;
{
    return x;
}

int prototypes_gnu_values(long* out)
{
    static const int v[] = { -3, 0, 250, 300, 65535, -70001 };
    int n = 0;
    for (int i = 0; i < (int)(sizeof v / sizeof *v); i += 1)
    {
        const int m = v[i];
        PUT(call_ten(m)), PUT(call_eleven(m)), PUT(truth(m)), PUT(truth(256));
        PUT(plain_call(m)), PUT(internal_call(m)), PUT(apart_call(m)), PUT(always_call(m)), PUT(maybe_call(m));
    }
    return n;
}
