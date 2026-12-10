// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4641: callee cross-linked with the other compiler's caller.

#include "complex.h"

_Complex float shared_cf = 1.5f;
_Complex double shared_cd = 3.25;
_Complex long double shared_cld = 5.5L;

void cx_init_shared(void)
{
    shared_cf = CX_MK(float, 1.5f, -2.5f);
    shared_cd = CX_MK(double, 3.25, 4.75);
    shared_cld = CX_MK(long double, 5.5L, -6.5L);
}

_Complex float cx_mul_cf(_Complex float a, _Complex float b)
{
    return a * b;
}

_Complex double cx_div_cd(_Complex double a, _Complex double b)
{
    return a / b;
}

_Complex long double cx_mul_cld(_Complex long double a, _Complex long double b)
{
    return a * b;
}

_Complex long double cx_div_cld(_Complex long double a, _Complex long double b)
{
    return a / b;
}

_Complex float cx_spill_cf(
    double d0, double d1, double d2, double d3, double d4, double d5, double d6,
    _Complex float in_xmm7, _Complex float on_stack)
{
    float s = (float)(d0 + d1 + d2 + d3 + d4 + d5 + d6);
    return CX_MK(float, CX_RE(float, in_xmm7) + CX_RE(float, on_stack) + s, CX_IM(float, in_xmm7) - CX_IM(float, on_stack));
}

_Complex double cx_spill_cd(
    double d0, double d1, double d2, double d3, double d4, double d5, double d6,
    _Complex double on_stack)
{
    double s = d0 + d1 + d2 + d3 + d4 + d5 + d6;
    return CX_MK(double, CX_RE(double, on_stack) + s, CX_IM(double, on_stack) * 2.0);
}

long cx_take_box(long before, struct ComplexBox box, long after)
{
    return (before != 11) + (box.c != 3) + (CX_RE(float, box.v) != 2.5f) + (CX_IM(float, box.v) != -4.5f) + (box.d != 7) + (after != 19);
}

struct ComplexBox cx_give_box(long seed)
{
    struct ComplexBox b = { (char)seed, CX_MK(float, (float)seed * 0.5f, (float)(-seed)), (char)(seed + 1) };
    return b;
}
