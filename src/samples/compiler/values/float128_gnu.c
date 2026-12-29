// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The binary128 spellings clang does not accept (#5600): the _Float128 keyword and the TS 18661-3 f128/F128 literal
// suffix, beside __float128 and q/Q, in declarations, typedefs, struct members, casts, sizeof, _Generic and macros
// (pasted and stringized), and conversions between __float128 and the complex types, through their real part.
// The values suite builds this program with wavefront and with gcc and compares their output.

#include <math.h>
#include <stdio.h>
#include <string.h>

#define F128_STR(x) #x
#define F128_XSTR(x) F128_STR(x)
#define F128_PASTE(a, b) a##b
#define F128_HALF 0.5q

typedef _Float128 F128T;

struct F128Gnu
{
    char c;
    _Float128 v;
    __float128 w;
};

_Float128 f128_gnu_a = 0.1f128;
_Float128 f128_gnu_b = 1.0F128 / 3;
F128T f128_gnu_c = 0x1.8p-2f128;
struct F128Gnu f128_gnu_s = { 'x', 2.5f128, 1e-4000F128 };
const char* f128_gnu_spelled = F128_XSTR(F128_HALF) " " F128_STR(0.1f128) " " F128_STR(_Float128);
const int f128_gnu_rel_c = isgreater(0.2f128, 0.1f128) | (islessgreater(0.1f128, 0.2f128) << 1) |
                           (islessgreater(NAN, 1.0f128) << 2) | (isunordered(NAN, 1.0f128) << 3);

static void f128_gnu_print(const char* name, _Float128 v)
{
    unsigned long long w[2];
    memcpy(w, &v, 16u);
    printf("%s %016llx%016llx\n", name, w[1], w[0]);
}

static F128_PASTE(_Float, 128) f128_gnu_twice(F128T x)
{
    return x + x;
}

int main(void)
{
    F128_PASTE(__float, 128) x = f128_gnu_a + f128_gnu_b * f128_gnu_c - F128_HALF;
    f128_gnu_print("a", f128_gnu_a);
    f128_gnu_print("b", f128_gnu_b);
    f128_gnu_print("c", f128_gnu_c);
    f128_gnu_print("x", x);
    f128_gnu_print("s.v", f128_gnu_s.v);
    f128_gnu_print("s.w", f128_gnu_s.w);
    f128_gnu_print("twice", f128_gnu_twice((_Float128)f128_gnu_s.c));
    printf("%s\n", f128_gnu_spelled);
    printf("%d %d %d %d\n", (int)sizeof(_Float128), (int)_Alignof(F128T), (int)__builtin_offsetof(struct F128Gnu, w),
           _Generic(x, __float128: 1, default: 0) + _Generic(f128_gnu_a, _Float128: 2, default: 0));
    printf("%.17g %.9g %lld\n", (double)f128_gnu_b, (float)f128_gnu_s.v, (long long)(f128_gnu_b * 1e18f128));
    _Complex double z = f128_gnu_s.v;
    _Complex long double w = f128_gnu_b;
    const double* const zp = (const double*)&z;
    printf("%g %g\n", zp[0], zp[1]);
    f128_gnu_print("from complex", (_Float128)z);
    f128_gnu_print("from complex long double", (_Float128)w);
    const _Float128 qnan = 0.0f128 / 0.0f128;
    printf("rel %d %d %d %d %d %d %d\n", f128_gnu_rel_c, isgreater(f128_gnu_b, f128_gnu_a),
           isgreaterequal(-0.0f128, 0.0f128), isless(f128_gnu_a, f128_gnu_b), islessequal(qnan, f128_gnu_a),
           islessgreater(f128_gnu_a, f128_gnu_b) + 2 * islessgreater(qnan, f128_gnu_a), isunordered(qnan, f128_gnu_b));
    return 0;
}
