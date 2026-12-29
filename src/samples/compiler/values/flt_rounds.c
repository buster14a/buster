// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Dynamic FLT_ROUNDS and __builtin_flt_rounds (#6882): public <float.h> macro expression,
// __has_builtin query truth, type and non-constant properties, runtime rounding-direction changes
// across calls/inlines/loops/register pressure, and coexistence with #pragma STDC FENV_ACCESS (#6796).

#include <float.h>

#if !defined(__has_builtin)
#error "__has_builtin is not defined"
#endif
#if !__has_builtin(__builtin_flt_rounds)
#error "__has_builtin(__builtin_flt_rounds) must be 1"
#endif
#define BUSTER_TEST_FLT_ROUNDS_NAME __builtin_flt_rounds
#if __has_builtin(BUSTER_TEST_FLT_ROUNDS_NAME)
#error "__has_builtin must not expand its argument directly"
#endif
#define BUSTER_TEST_HAS_BUILTIN(name) __has_builtin(name)
#if !BUSTER_TEST_HAS_BUILTIN(BUSTER_TEST_FLT_ROUNDS_NAME)
#error "macro wrapper around __has_builtin(__builtin_flt_rounds) must be 1"
#endif
#if !defined(FLT_ROUNDS)
#error "FLT_ROUNDS is not defined"
#endif

_Static_assert(sizeof(FLT_ROUNDS) == sizeof(int), "FLT_ROUNDS has type int");
_Static_assert(sizeof(__builtin_flt_rounds()) == sizeof(int), "__builtin_flt_rounds returns int");
_Static_assert(_Generic(FLT_ROUNDS, int: 1, default: 0) == 1, "FLT_ROUNDS generic int");
_Static_assert(_Generic(__builtin_flt_rounds(), int: 1, default: 0) == 1, "__builtin_flt_rounds generic int");
_Static_assert(__builtin_types_compatible_p(__typeof__(FLT_ROUNDS), int), "typeof FLT_ROUNDS is int");

enum
{
    BUSTER_FLT_ROUNDS_UNEVAL_A = 1 ? 7 : FLT_ROUNDS,
    BUSTER_FLT_ROUNDS_UNEVAL_B = 0 ? __builtin_flt_rounds() : 9,
};
_Static_assert(BUSTER_FLT_ROUNDS_UNEVAL_A == 7 && BUSTER_FLT_ROUNDS_UNEVAL_B == 9, "unevaluated ternary arms");

void flt_rounds_ext_set(int mode);

int flt_rounds_macro(void)
{
    return FLT_ROUNDS;
}

int flt_rounds_builtin(void)
{
    return __builtin_flt_rounds();
}

int flt_rounds_const_p_macro(void)
{
    return __builtin_constant_p(FLT_ROUNDS);
}

int flt_rounds_const_p_builtin(void)
{
    return __builtin_constant_p(__builtin_flt_rounds());
}

static inline int flt_rounds_inline_helper(void)
{
    return FLT_ROUNDS;
}

static inline __attribute__((always_inline)) int flt_rounds_ai_helper(void)
{
    return __builtin_flt_rounds();
}

int flt_rounds_across_call(int next_mode)
{
    const int before = FLT_ROUNDS;
    flt_rounds_ext_set(next_mode);
    const int after = FLT_ROUNDS;
    return before * 10 + after;
}

int flt_rounds_inline_across_call(int next_mode)
{
    const int before = flt_rounds_inline_helper();
    flt_rounds_ext_set(next_mode);
    const int after = flt_rounds_ai_helper();
    return before * 10 + after;
}

void flt_rounds_loop(const int* modes, int* out, int count)
{
    for (int i = 0; i < count; i += 1)
    {
        flt_rounds_ext_set(modes[i]);
        out[i] = FLT_ROUNDS;
    }
}

int flt_rounds_reg_pressure(int a, int b, int c, int d, int shift)
{
    const int x = (a << (shift & 7)) + (b * 3);
    const int r1 = FLT_ROUNDS;
    const int y = (c >> (shift & 3)) ^ (d + 11);
    const int r2 = __builtin_flt_rounds();
    return x + y + r1 * 100 + r2 * 1000;
}

int flt_rounds_unused(int v)
{
    (void)FLT_ROUNDS;
    (void)__builtin_flt_rounds();
    return v + 1;
}

#pragma STDC FENV_ACCESS ON
int flt_rounds_fenv_on(double a, double b)
{
    const int r = FLT_ROUNDS;
    const int cmp = a < b;
    return r * 10 + cmp;
}

#pragma STDC FENV_ACCESS OFF
int flt_rounds_fenv_off(double a, double b)
{
    const int r = FLT_ROUNDS;
    const int cmp = a < b;
    return r * 10 + cmp;
}

#pragma STDC FENV_ACCESS DEFAULT
int flt_rounds_fenv_default(void)
{
    return FLT_ROUNDS;
}
